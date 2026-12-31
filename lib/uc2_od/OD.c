/*******************************************************************************
 * UC2 CANopen Object Dictionary — CANopenNode v4
 *
 * Manually maintained from uc2_canopen_registry.yaml.
 * Long-term: generate with tools/regenerate_all.py or export from
 * DOCUMENTATION/openUC2_satellite.eds via CANopenEditor.
 *
 * Replaces the trainer OD (lib/ESP32_CanOpenNode/src/OD.c) which used
 * 0x6000/0x6200/0x6401.  Motor commands now use UC2 entries at 0x2000+.
 ******************************************************************************/

#define OD_DEFINITION
#include "301/CO_ODinterface.h"
#include "OD.h"

#if CO_VERSION_MAJOR < 4
#error This Object dictionary requires CANopenNode V4.0 or above!
#endif

/* Sub-index 0 (array length) constants for UC2 arrays without _sub0 fields */
static uint8_t sub0_2 = 2;
static uint8_t sub0_4 = 4;
static uint8_t sub0_8 = 8;
static uint8_t sub0_13 = 13;

/*******************************************************************************
 * Persistent communication parameters
 ******************************************************************************/
OD_ATTR_PERSIST_COMM OD_PERSIST_COMM_t OD_PERSIST_COMM = {
    .x1000_deviceType = 0x00000000,
    .x1005_COB_ID_SYNCMessage = 0x00000080,
    .x1006_communicationCyclePeriod = 0x00000000,
    .x1007_synchronousWindowLength = 0x00000000,
    .x1012_COB_IDTimeStampObject = 0x00000100,
    .x1014_COB_ID_EMCY = 0x00000080,
    .x1015_inhibitTimeEMCY = 0x0000,
    .x1016_consumerHeartbeatTime_sub0 = 0x08,
    .x1016_consumerHeartbeatTime = {0,0,0,0,0,0,0,0},
    .x1017_producerHeartbeatTime = 0x03E8,
    .x1018_identity = {
        .highestSub_indexSupported = 0x04,
        .vendor_ID       = 0x00001234,
        .productCode     = 0x00000001,
        .revisionNumber  = 0x00000001,
        .serialNumber    = 0x00000001
    },
    .x1019_synchronousCounterOverflowValue = 0x00,
    .x1280_SDOClientParameter = {
        .highestSub_indexSupported = 0x03,
        .COB_IDClientToServerTx = 0x80000000,
        .COB_IDServerToClientRx = 0x80000000,
        .node_IDOfTheSDOServer  = 0x01
    },
    /* RPDO comm params (4 RPDOs — 1400..1403)
     * Master uses these to receive TPDO1 from slaves at node-ids 10..13.
     * COB-ID = 0x180 + slaveNodeId.  Slave's TPDO1 carries motor position+status.
     * CO_main_task sets bit 31 (disabled) on slaves: they publish their own values
     * in the same OD slots. */
    .x1400_RPDOCommunicationParameter = {
        .highestSub_indexSupported = 0x05,
        .COB_IDUsedByRPDO = 0x0000018A,  /* 0x180 + node 10 (slave slot 0) */
        .transmissionType = 0xFE,
        .eventTimer = 0x0000
    },
    .x1401_RPDOCommunicationParameter = {
        .highestSub_indexSupported = 0x05,
        .COB_IDUsedByRPDO = 0x0000018B,  /* 0x180 + node 11 (slave slot 1) */
        .transmissionType = 0xFE,
        .eventTimer = 0x0000
    },
    .x1402_RPDOCommunicationParameter = {
        .highestSub_indexSupported = 0x05,
        .COB_IDUsedByRPDO = 0x0000018C,  /* 0x180 + node 12 (slave slot 2) */
        .transmissionType = 0xFE,
        .eventTimer = 0x0000
    },
    .x1403_RPDOCommunicationParameter = {
        .highestSub_indexSupported = 0x05,
        .COB_IDUsedByRPDO = 0x0000018D,  /* 0x180 + node 13 (slave slot 3) */
        .transmissionType = 0xFE,
        .eventTimer = 0x0000
    },
    /* RPDO mapping: each RPDO maps the incoming TPDO payload into a different
     * OD sub-index so 4 slaves can coexist without overwriting each other.
     * Layout matches slave TPDO1: i32 pos (0x2001 sub N) + u8 status (0x2004 sub N)
     * + u8 id of the command it belongs to (0x2017 sub N). */
    .x1600_RPDOMappingParameter = { .n=3, .o1=0x20010120, .o2=0x20040108, .o3=0x20170108,.o4=0,.o5=0,.o6=0,.o7=0,.o8=0 },
    .x1601_RPDOMappingParameter = { .n=3, .o1=0x20010220, .o2=0x20040208, .o3=0x20170208,.o4=0,.o5=0,.o6=0,.o7=0,.o8=0 },
    .x1602_RPDOMappingParameter = { .n=3, .o1=0x20010320, .o2=0x20040308, .o3=0x20170308,.o4=0,.o5=0,.o6=0,.o7=0,.o8=0 },
    .x1603_RPDOMappingParameter = { .n=3, .o1=0x20010420, .o2=0x20040408, .o3=0x20170408,.o4=0,.o5=0,.o6=0,.o7=0,.o8=0 },
    /* TPDO comm params (1800..1803)
     * TPDO1 (0x1800): motor state push — event-driven (type 254).
     * COB-ID uses dynamic node-id: bit 30 set = stack adds node-id at init.
     * inhibitTime = 100 (100 * 100 µs = 10 ms min gap between frames).
     * eventTimer = 500 ms heartbeat fallback so master detects stale slaves. */
    .x1800_TPDOCommunicationParameter = {
        .highestSub_indexSupported = 0x06,
        .COB_IDUsedByTPDO = 0x40000180,  /* bit30=1: stack adds node-id */
        .transmissionType = 0xFE,        /* event-driven */
        .inhibitTime = 0x0064,           /* 100 * 100us = 10 ms */
        .eventTimer  = 0x01F4,           /* 500 ms */
        .SYNCStartValue = 0x00
    },
    /* TPDO2 (0x1801): GPIO slave input push.
     * Default COB-ID has bit 31 set (invalid) so motor/LED/galvo slaves never
     * emit. The GPIO slave clears bit 31 at boot (see GpioCanSlave::setup)
     * which activates the mapping below: 4x u8 digital input + 2x u16 analog.
     * eventTimer = 0: NO periodic transmission — sensor values must not be
     * broadcast on the bus. TPDO2 fires only on CO_TPDOsendRequest (digital
     * edge / collision trip). Node liveness comes from the CANopen heartbeat
     * (0x1017, 1000 ms) which the master's CAN_ctrl_task already accepts. */
    .x1801_TPDOCommunicationParameter = {
        .highestSub_indexSupported = 0x06,
        .COB_IDUsedByTPDO = 0xC0000280,
        .transmissionType = 0xFE,
        .inhibitTime = 0x0064,           /* 10 ms min gap */
        .eventTimer  = 0x0000,           /* no periodic push — edges only */
        .SYNCStartValue = 0x00
    },
    /* TPDO3 (0x1802): strobed-sweep position latch (motor slaves only).
     * Invalid by default (bit 31) so no node emits it. Motor slaves write
     * 0x40000380 at boot (SyncLatch::setupSlave); 0x380 is the stack's
     * predefined TPDO3 base, so CANopenNode adds the node-id -> 0x380+id.
     * Event-driven, no inhibit, no event timer: it only goes out when the
     * latch requests it after a SYNC. */
    .x1802_TPDOCommunicationParameter = {
        .highestSub_indexSupported = 0x06,
        .COB_IDUsedByTPDO = 0x80000380,
        .transmissionType = 0xFE,
        .inhibitTime = 0x0000,
        .eventTimer  = 0x0000,
        .SYNCStartValue = 0x00
    },
    .x1803_TPDOCommunicationParameter = {
        .highestSub_indexSupported = 0x06,
        .COB_IDUsedByTPDO = 0x80000580,
        .transmissionType = 0xFE,
        .inhibitTime = 0x0000,
        .eventTimer  = 0x0000,
        .SYNCStartValue = 0x00
    },
    /* TPDO mapping: TPDO1 carries motor actual position (i32) + status word (u8)
     * + id of the command the status belongs to (u8). Status bits: motor/MotionReport.h.
     * Slave writes all 4 sub-indices identically (single-motor slave); the master's
     * RPDOs pick the correct sub-index per slot.  Total payload = 6 bytes. */
    .x1A00_TPDOMappingParameter = { .n=3, .o1=0x20010120, .o2=0x20040108, .o3=0x20170108,.o4=0,.o5=0,.o6=0,.o7=0,.o8=0 },
    /* TPDO2 (used by GPIO slave): 4x digital input u8 + 2x analog input u16.
     * Layout in 8 byte payload:
     *   byte 0 = x2300 sub 1 (digital in 1, e.g. E-stop)
     *   byte 1 = x2300 sub 2 (digital in 2)
     *   byte 2 = x2300 sub 3 (digital in 3)
     *   byte 3 = x2300 sub 4 (collision-threshold trip bit + flags)
     *   byte 4..5 = x2310 sub 1 (analog in 1, raw u16)
     *   byte 6..7 = x2310 sub 2 (analog in 2, raw u16) */
    .x1A01_TPDOMappingParameter = { .n=6,
        .o1=0x23000108, .o2=0x23000208, .o3=0x23000308, .o4=0x23000408,
        .o5=0x23100110, .o6=0x23100210,
        .o7=0, .o8=0 },
    /* TPDO3: latched sync position (i32, 0x200C sub1) + sync count (u16, 0x200D sub1) = 6 bytes */
    .x1A02_TPDOMappingParameter = { .n=2, .o1=0x200C0120, .o2=0x200D0110, .o3=0,.o4=0,.o5=0,.o6=0,.o7=0,.o8=0 },
    .x1A03_TPDOMappingParameter = { .n=0, .o1=0,.o2=0,.o3=0,.o4=0,.o5=0,.o6=0,.o7=0,.o8=0 },
};

/*******************************************************************************
 * Volatile RAM area (zero-initialised)
 ******************************************************************************/
OD_ATTR_RAM OD_RAM_t OD_RAM = {
    .x1001_errorRegister = 0x00,
    .x1003_pre_definedErrorField_sub0 = 0,
    .x1010_storeParameters_sub0 = OD_CNT_ARR_1010,
    .x1010_storeParameters = {0x00000001, 0x00000001, 0x00000001, 0x00000001},
    .x1011_restoreDefaultParameters_sub0 = OD_CNT_ARR_1011,
    .x1011_restoreDefaultParameters = {0x00000001, 0x00000001, 0x00000001, 0x00000001},
    .x1200_SDOServerParameter = {
        .highestSub_indexSupported = 0x02,
        .COB_IDClientToServerRx = 0x00000600,
        .COB_IDServerToClientTx = 0x00000580
    }
};

/*******************************************************************************
 * OD object descriptor structures (constant, placed in flash via CO_PROGMEM)
 ******************************************************************************/
typedef struct {
    /* CiA 301 communication */
    OD_obj_var_t    o_1000_deviceType;
    OD_obj_var_t    o_1001_errorRegister;
    OD_obj_array_t  o_1003_pre_definedErrorField;
    OD_obj_var_t    o_1005_COB_ID_SYNCMessage;
    OD_obj_var_t    o_1006_communicationCyclePeriod;
    OD_obj_var_t    o_1007_synchronousWindowLength;
    OD_obj_array_t  o_1010_storeParameters;
    OD_obj_array_t  o_1011_restoreDefaultParameters;
    OD_obj_var_t    o_1012_COB_IDTimeStampObject;
    OD_obj_var_t    o_1014_COB_ID_EMCY;
    OD_obj_var_t    o_1015_inhibitTimeEMCY;
    OD_obj_array_t  o_1016_consumerHeartbeatTime;
    OD_obj_var_t    o_1017_producerHeartbeatTime;
    OD_obj_record_t o_1018_identity[5];
    OD_obj_var_t    o_1019_synchronousCounterOverflowValue;
    OD_obj_record_t o_1200_SDOServerParameter[3];
    OD_obj_record_t o_1280_SDOClientParameter[4];
    /* RPDO comm+map (x4) */
    OD_obj_record_t o_1400_RPDOCommunicationParameter[4];
    OD_obj_record_t o_1401_RPDOCommunicationParameter[4];
    OD_obj_record_t o_1402_RPDOCommunicationParameter[4];
    OD_obj_record_t o_1403_RPDOCommunicationParameter[4];
    OD_obj_record_t o_1600_RPDOMappingParameter[9];
    OD_obj_record_t o_1601_RPDOMappingParameter[9];
    OD_obj_record_t o_1602_RPDOMappingParameter[9];
    OD_obj_record_t o_1603_RPDOMappingParameter[9];
    /* TPDO comm+map (x4) */
    OD_obj_record_t o_1800_TPDOCommunicationParameter[6];
    OD_obj_record_t o_1801_TPDOCommunicationParameter[6];
    OD_obj_record_t o_1802_TPDOCommunicationParameter[6];
    OD_obj_record_t o_1803_TPDOCommunicationParameter[6];
    OD_obj_record_t o_1A00_TPDOMappingParameter[9];
    OD_obj_record_t o_1A01_TPDOMappingParameter[9];
    OD_obj_record_t o_1A02_TPDOMappingParameter[9];
    OD_obj_record_t o_1A03_TPDOMappingParameter[9];
    /* UC2 motor (0x2000-0x200A) */
    OD_obj_array_t  o_2000_motor_target_position;
    OD_obj_array_t  o_2001_motor_actual_position;
    OD_obj_array_t  o_2002_motor_speed;
    OD_obj_var_t    o_2003_motor_command_word;
    OD_obj_array_t  o_2004_motor_status_word;
    OD_obj_array_t  o_2005_motor_enable;
    OD_obj_array_t  o_2006_motor_acceleration;
    OD_obj_array_t  o_2007_motor_is_absolute;
    OD_obj_array_t  o_2008_motor_min_position;
    OD_obj_array_t  o_2009_motor_max_position;
    OD_obj_array_t  o_200A_motor_jerk;
    OD_obj_array_t  o_200B_motor_is_forever;
    OD_obj_array_t  o_200C_motor_sync_position;
    OD_obj_array_t  o_200D_motor_sync_count;
    OD_obj_array_t  o_200E_motor_sync_latch_enable;
    OD_obj_array_t  o_200F_motor_command_id;
    /* UC2 homing (0x2010-0x2015), id of the reported command (0x2017) */
    OD_obj_array_t  o_2010_homing_command;
    OD_obj_array_t  o_2011_homing_speed;
    OD_obj_array_t  o_2012_homing_direction;
    OD_obj_array_t  o_2013_homing_timeout;
    OD_obj_array_t  o_2014_homing_endstop_release;
    OD_obj_array_t  o_2015_homing_endstop_polarity;
    OD_obj_array_t  o_2017_motor_reported_id;
    /* UC2 TMC (0x2020-0x2027) */
    OD_obj_array_t  o_2020_tmc_microsteps;
    OD_obj_array_t  o_2021_tmc_rms_current;
    OD_obj_array_t  o_2022_tmc_stallguard_threshold;
    OD_obj_array_t  o_2023_tmc_coolstep_semin;
    OD_obj_array_t  o_2024_tmc_coolstep_semax;
    OD_obj_array_t  o_2025_tmc_blank_time;
    OD_obj_array_t  o_2026_tmc_toff;
    OD_obj_array_t  o_2027_tmc_stall_count;
    /* UC2 hard limits (0x2030-0x2032) */
    OD_obj_array_t  o_2030_hardlimit_command;
    OD_obj_array_t  o_2031_hardlimit_enabled;
    OD_obj_array_t  o_2032_hardlimit_polarity;
    /* UC2 axis closed-loop feedback (0x2040-0x204B) */
    OD_obj_array_t  o_2040_axis_measured_steps;
    OD_obj_array_t  o_2041_axis_position_error_steps;
    OD_obj_array_t  o_2042_axis_mode;
    OD_obj_array_t  o_2043_axis_health;
    OD_obj_array_t  o_2044_axis_fault;
    OD_obj_array_t  o_2045_axis_reset;
    OD_obj_array_t  o_2046_axis_calibrated;
    OD_obj_array_t  o_2047_axis_referenced;
    OD_obj_array_t  o_2048_axis_calibrate;
    OD_obj_array_t  o_2049_axis_counts_per_step_q16;
    OD_obj_array_t  o_204A_axis_backlash_steps;
    OD_obj_array_t  o_204B_axis_raw_counts;
    /* UC2 laser (0x2100-0x2106) */
    OD_obj_array_t  o_2100_laser_pwm_value;
    OD_obj_array_t  o_2101_laser_max_value;
    OD_obj_array_t  o_2102_laser_pwm_frequency;
    OD_obj_array_t  o_2103_laser_pwm_resolution;
    OD_obj_var_t    o_2106_laser_safety_state;
    OD_obj_array_t  o_2107_laser_strobe_enable;
    OD_obj_array_t  o_2108_laser_strobe_delay_us;
    OD_obj_array_t  o_2109_laser_strobe_width_us;
    OD_obj_array_t  o_210A_laser_strobe_count;
    /* UC2 LED (0x2200-0x2221) */
    OD_obj_var_t    o_2200_led_array_mode;
    OD_obj_var_t    o_2201_led_brightness;
    OD_obj_var_t    o_2202_led_uniform_colour;
    OD_obj_var_t    o_2203_led_pixel_count;
    OD_obj_var_t    o_2210_led_pixel_data;
    OD_obj_var_t    o_2211_led_single_pixel;
    OD_obj_var_t    o_2212_led_shape;
    OD_obj_var_t    o_2220_led_pattern_id;
    OD_obj_var_t    o_2221_led_pattern_speed;
    /* UC2 digital I/O (0x2300-0x2301) */
    OD_obj_array_t  o_2300_digital_input_state;
    OD_obj_array_t  o_2301_digital_output_command;
    /* UC2 analog I/O (0x2310) */
    OD_obj_array_t  o_2310_analog_input_value;
    /* UC2 collision detector (0x2330-0x2334) */
    OD_obj_var_t    o_2330_collision_reference;
    OD_obj_var_t    o_2331_collision_threshold;
    OD_obj_var_t    o_2332_collision_sensitivity;
    OD_obj_var_t    o_2333_collision_command;
    OD_obj_var_t    o_2334_collision_mean;
    OD_obj_var_t    o_2335_collision_mode;
    OD_obj_var_t    o_2336_collision_sigma;
    /* UC2 encoder (0x2340) */
    OD_obj_array_t  o_2340_encoder_position;
    /* UC2 generic I2C passthrough (0x2350-0x2354) */
    OD_obj_var_t    o_2350_i2c_command;
    OD_obj_var_t    o_2351_i2c_trigger;
    OD_obj_var_t    o_2352_i2c_status;
    OD_obj_var_t    o_2353_i2c_response;
    OD_obj_var_t    o_2354_i2c_resp_len;
    /* UC2 galvo (0x2600-0x260F) */
    OD_obj_array_t  o_2600_galvo_target_position;
    OD_obj_array_t  o_2601_galvo_actual_position;
    OD_obj_var_t    o_2602_galvo_command_word;
    OD_obj_var_t    o_2603_galvo_status_word;
    OD_obj_var_t    o_2604_galvo_scan_speed;
    OD_obj_var_t    o_2605_galvo_n_steps_line;
    OD_obj_var_t    o_2606_galvo_n_steps_pixel;
    OD_obj_var_t    o_2607_galvo_d_steps_line;
    OD_obj_var_t    o_2608_galvo_d_steps_pixel;
    OD_obj_var_t    o_2609_galvo_t_pre_us;
    OD_obj_var_t    o_260A_galvo_t_post_us;
    OD_obj_var_t    o_260B_galvo_x_start;
    OD_obj_var_t    o_260C_galvo_y_start;
    OD_obj_var_t    o_260D_galvo_x_step;
    OD_obj_var_t    o_260E_galvo_y_step;
    OD_obj_var_t    o_260F_galvo_camera_trigger_mode;
    OD_obj_var_t    o_2610_galvo_points_data;
    OD_obj_array_t  o_2611_galvo_circle;
    /* UC2 system (0x2500-0x250B) */
    OD_obj_var_t    o_2500_firmware_version_string;
    OD_obj_var_t    o_2501_board_name;
    OD_obj_var_t    o_2503_uptime_seconds;
    OD_obj_var_t    o_2504_free_heap_bytes;
    OD_obj_var_t    o_2505_can_error_counter;
    OD_obj_var_t    o_2507_reboot_command;
    OD_obj_var_t    o_2508_build_timestamp;
    OD_obj_var_t    o_2509_mac_address;
    OD_obj_var_t    o_250A_commanded_node_id;
    OD_obj_var_t    o_250B_protocol;
    /* UC2 LED panel display (0x2A00-0x2A01) */
    OD_obj_var_t    o_2A00_display_json;
    OD_obj_var_t    o_2A01_display_state;
    /* UC2 OTA (0x2F00-0x2F05) */
    OD_obj_var_t    o_2F00_ota_firmware_data;
    OD_obj_var_t    o_2F01_ota_firmware_size;
    OD_obj_var_t    o_2F02_ota_firmware_crc32;
    OD_obj_var_t    o_2F03_ota_status;
    OD_obj_var_t    o_2F04_ota_bytes_received;
    OD_obj_var_t    o_2F05_ota_error_code;
} ODObjs_t;

/* Helpers — build a standard 4-entry RPDO comm descriptor (sub 0,1,2,5) */
#define _RPDO_COMM(fld) { \
    { .dataOrig=&OD_PERSIST_COMM.fld.highestSub_indexSupported, .subIndex=0, .attribute=ODA_SDO_R,        .dataLength=1 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.COB_IDUsedByRPDO,         .subIndex=1, .attribute=ODA_SDO_RW|ODA_MB,.dataLength=4 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.transmissionType,         .subIndex=2, .attribute=ODA_SDO_RW,        .dataLength=1 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.eventTimer,               .subIndex=5, .attribute=ODA_SDO_RW|ODA_MB,.dataLength=2 }, \
}

/* Helper — 9-entry RPDO/TPDO mapping descriptor */
#define _PDO_MAP(fld) { \
    { .dataOrig=&OD_PERSIST_COMM.fld.n,  .subIndex=0, .attribute=ODA_SDO_RW,        .dataLength=1 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.o1, .subIndex=1, .attribute=ODA_SDO_RW|ODA_MB, .dataLength=4 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.o2, .subIndex=2, .attribute=ODA_SDO_RW|ODA_MB, .dataLength=4 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.o3, .subIndex=3, .attribute=ODA_SDO_RW|ODA_MB, .dataLength=4 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.o4, .subIndex=4, .attribute=ODA_SDO_RW|ODA_MB, .dataLength=4 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.o5, .subIndex=5, .attribute=ODA_SDO_RW|ODA_MB, .dataLength=4 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.o6, .subIndex=6, .attribute=ODA_SDO_RW|ODA_MB, .dataLength=4 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.o7, .subIndex=7, .attribute=ODA_SDO_RW|ODA_MB, .dataLength=4 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.o8, .subIndex=8, .attribute=ODA_SDO_RW|ODA_MB, .dataLength=4 }, \
}

/* Helper — 6-entry TPDO comm descriptor (sub 0,1,2,3,5,6) */
#define _TPDO_COMM(fld) { \
    { .dataOrig=&OD_PERSIST_COMM.fld.highestSub_indexSupported, .subIndex=0, .attribute=ODA_SDO_R,        .dataLength=1 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.COB_IDUsedByTPDO,         .subIndex=1, .attribute=ODA_SDO_RW|ODA_MB,.dataLength=4 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.transmissionType,         .subIndex=2, .attribute=ODA_SDO_RW,        .dataLength=1 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.inhibitTime,              .subIndex=3, .attribute=ODA_SDO_RW|ODA_MB,.dataLength=2 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.eventTimer,               .subIndex=5, .attribute=ODA_SDO_RW|ODA_MB,.dataLength=2 }, \
    { .dataOrig=&OD_PERSIST_COMM.fld.SYNCStartValue,           .subIndex=6, .attribute=ODA_SDO_RW,        .dataLength=1 }, \
}

/* Helper — array of 4 x int32 (multi-byte) */
#define _ARR4_I32(ramfld, attr) { \
    .dataOrig0 = &sub0_4, \
    .dataOrig  = &OD_RAM.ramfld[0], \
    .attribute0 = ODA_SDO_R, \
    .attribute   = (attr) | ODA_MB, \
    .dataElementLength = 4, \
    .dataElementSizeof = sizeof(int32_t) \
}

/* Helper — array of 4 x uint32 (multi-byte) */
#define _ARR4_U32(ramfld, attr) { \
    .dataOrig0 = &sub0_4, \
    .dataOrig  = &OD_RAM.ramfld[0], \
    .attribute0 = ODA_SDO_R, \
    .attribute   = (attr) | ODA_MB, \
    .dataElementLength = 4, \
    .dataElementSizeof = sizeof(uint32_t) \
}

/* Helper — array of 4 x uint16 (multi-byte) */
#define _ARR4_U16(ramfld, attr) { \
    .dataOrig0 = &sub0_4, \
    .dataOrig  = &OD_RAM.ramfld[0], \
    .attribute0 = ODA_SDO_R, \
    .attribute   = (attr) | ODA_MB, \
    .dataElementLength = 2, \
    .dataElementSizeof = sizeof(uint16_t) \
}

/* Helper — array of 4 x uint8 (single-byte) */
#define _ARR4_U8(ramfld, attr) { \
    .dataOrig0 = &sub0_4, \
    .dataOrig  = &OD_RAM.ramfld[0], \
    .attribute0 = ODA_SDO_R, \
    .attribute   = (attr), \
    .dataElementLength = 1, \
    .dataElementSizeof = sizeof(uint8_t) \
}

/* Helper — array of 8 x uint8 (single-byte) */
#define _ARR8_U8(ramfld, attr) { \
    .dataOrig0 = &sub0_8, \
    .dataOrig  = &OD_RAM.ramfld[0], \
    .attribute0 = ODA_SDO_R, \
    .attribute   = (attr), \
    .dataElementLength = 1, \
    .dataElementSizeof = sizeof(uint8_t) \
}

/* Helper — array of 8 x uint16 (multi-byte) */
#define _ARR8_U16(ramfld, attr) { \
    .dataOrig0 = &sub0_8, \
    .dataOrig  = &OD_RAM.ramfld[0], \
    .attribute0 = ODA_SDO_R, \
    .attribute   = (attr) | ODA_MB, \
    .dataElementLength = 2, \
    .dataElementSizeof = sizeof(uint16_t) \
}

/* Helper — array of 2 x int32 (multi-byte, for galvo X/Y) */
#define _ARR2_I32(ramfld, attr) { \
    .dataOrig0 = &sub0_2, \
    .dataOrig  = &OD_RAM.ramfld[0], \
    .attribute0 = ODA_SDO_R, \
    .attribute   = (attr) | ODA_MB, \
    .dataElementLength = 4, \
    .dataElementSizeof = sizeof(int32_t) \
}

static CO_PROGMEM ODObjs_t ODObjs = {
    /* 0x1000 — Device type */
    .o_1000_deviceType = {
        .dataOrig = &OD_PERSIST_COMM.x1000_deviceType,
        .attribute = ODA_SDO_R | ODA_MB,
        .dataLength = 4
    },
    /* 0x1001 — Error register */
    .o_1001_errorRegister = {
        .dataOrig = &OD_RAM.x1001_errorRegister,
        .attribute = ODA_SDO_R | ODA_TPDO,
        .dataLength = 1
    },
    /* 0x1003 — Pre-defined error field */
    .o_1003_pre_definedErrorField = {
        .dataOrig0 = NULL,
        .dataOrig  = NULL,
        .attribute0 = ODA_SDO_RW,
        .attribute   = ODA_SDO_R | ODA_MB,
        .dataElementLength = 4,
        .dataElementSizeof = sizeof(uint32_t)
    },
    /* 0x1005 — COB-ID SYNC */
    .o_1005_COB_ID_SYNCMessage = {
        .dataOrig = &OD_PERSIST_COMM.x1005_COB_ID_SYNCMessage,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 4
    },
    /* 0x1006 — Comm cycle period */
    .o_1006_communicationCyclePeriod = {
        .dataOrig = &OD_PERSIST_COMM.x1006_communicationCyclePeriod,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 4
    },
    /* 0x1007 — Sync window */
    .o_1007_synchronousWindowLength = {
        .dataOrig = &OD_PERSIST_COMM.x1007_synchronousWindowLength,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 4
    },
    /* 0x1010 — Store parameters */
    .o_1010_storeParameters = {
        .dataOrig0 = &OD_RAM.x1010_storeParameters_sub0,
        .dataOrig  = &OD_RAM.x1010_storeParameters[0],
        .attribute0 = ODA_SDO_R,
        .attribute   = ODA_SDO_RW | ODA_MB,
        .dataElementLength = 4,
        .dataElementSizeof = sizeof(uint32_t)
    },
    /* 0x1011 — Restore defaults */
    .o_1011_restoreDefaultParameters = {
        .dataOrig0 = &OD_RAM.x1011_restoreDefaultParameters_sub0,
        .dataOrig  = &OD_RAM.x1011_restoreDefaultParameters[0],
        .attribute0 = ODA_SDO_R,
        .attribute   = ODA_SDO_RW | ODA_MB,
        .dataElementLength = 4,
        .dataElementSizeof = sizeof(uint32_t)
    },
    /* 0x1012 — COB-ID timestamp */
    .o_1012_COB_IDTimeStampObject = {
        .dataOrig = &OD_PERSIST_COMM.x1012_COB_IDTimeStampObject,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 4
    },
    /* 0x1014 — COB-ID EMCY */
    .o_1014_COB_ID_EMCY = {
        .dataOrig = &OD_PERSIST_COMM.x1014_COB_ID_EMCY,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 4
    },
    /* 0x1015 — Inhibit time EMCY */
    .o_1015_inhibitTimeEMCY = {
        .dataOrig = &OD_PERSIST_COMM.x1015_inhibitTimeEMCY,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 2
    },
    /* 0x1016 — Consumer heartbeat time */
    .o_1016_consumerHeartbeatTime = {
        .dataOrig0 = &OD_PERSIST_COMM.x1016_consumerHeartbeatTime_sub0,
        .dataOrig  = &OD_PERSIST_COMM.x1016_consumerHeartbeatTime[0],
        .attribute0 = ODA_SDO_R,
        .attribute   = ODA_SDO_RW | ODA_MB,
        .dataElementLength = 4,
        .dataElementSizeof = sizeof(uint32_t)
    },
    /* 0x1017 — Producer heartbeat time */
    .o_1017_producerHeartbeatTime = {
        .dataOrig = &OD_PERSIST_COMM.x1017_producerHeartbeatTime,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 2
    },
    /* 0x1018 — Identity */
    .o_1018_identity = {
        { .dataOrig=&OD_PERSIST_COMM.x1018_identity.highestSub_indexSupported, .subIndex=0, .attribute=ODA_SDO_R,        .dataLength=1 },
        { .dataOrig=&OD_PERSIST_COMM.x1018_identity.vendor_ID,                 .subIndex=1, .attribute=ODA_SDO_R|ODA_MB, .dataLength=4 },
        { .dataOrig=&OD_PERSIST_COMM.x1018_identity.productCode,               .subIndex=2, .attribute=ODA_SDO_R|ODA_MB, .dataLength=4 },
        { .dataOrig=&OD_PERSIST_COMM.x1018_identity.revisionNumber,            .subIndex=3, .attribute=ODA_SDO_R|ODA_MB, .dataLength=4 },
        { .dataOrig=&OD_PERSIST_COMM.x1018_identity.serialNumber,              .subIndex=4, .attribute=ODA_SDO_R|ODA_MB, .dataLength=4 }
    },
    /* 0x1019 — SYNC counter overflow */
    .o_1019_synchronousCounterOverflowValue = {
        .dataOrig = &OD_PERSIST_COMM.x1019_synchronousCounterOverflowValue,
        .attribute = ODA_SDO_RW,
        .dataLength = 1
    },
    /* 0x1200 — SDO server parameter */
    .o_1200_SDOServerParameter = {
        { .dataOrig=&OD_RAM.x1200_SDOServerParameter.highestSub_indexSupported, .subIndex=0, .attribute=ODA_SDO_R,              .dataLength=1 },
        { .dataOrig=&OD_RAM.x1200_SDOServerParameter.COB_IDClientToServerRx,   .subIndex=1, .attribute=ODA_SDO_R|ODA_TPDO|ODA_MB, .dataLength=4 },
        { .dataOrig=&OD_RAM.x1200_SDOServerParameter.COB_IDServerToClientTx,   .subIndex=2, .attribute=ODA_SDO_R|ODA_TPDO|ODA_MB, .dataLength=4 }
    },
    /* 0x1280 — SDO client parameter */
    .o_1280_SDOClientParameter = {
        { .dataOrig=&OD_PERSIST_COMM.x1280_SDOClientParameter.highestSub_indexSupported, .subIndex=0, .attribute=ODA_SDO_R,                 .dataLength=1 },
        { .dataOrig=&OD_PERSIST_COMM.x1280_SDOClientParameter.COB_IDClientToServerTx,    .subIndex=1, .attribute=ODA_SDO_RW|ODA_TRPDO|ODA_MB, .dataLength=4 },
        { .dataOrig=&OD_PERSIST_COMM.x1280_SDOClientParameter.COB_IDServerToClientRx,    .subIndex=2, .attribute=ODA_SDO_RW|ODA_TRPDO|ODA_MB, .dataLength=4 },
        { .dataOrig=&OD_PERSIST_COMM.x1280_SDOClientParameter.node_IDOfTheSDOServer,     .subIndex=3, .attribute=ODA_SDO_RW,                 .dataLength=1 }
    },
    /* RPDO comm (1400-1403) */
    .o_1400_RPDOCommunicationParameter = _RPDO_COMM(x1400_RPDOCommunicationParameter),
    .o_1401_RPDOCommunicationParameter = _RPDO_COMM(x1401_RPDOCommunicationParameter),
    .o_1402_RPDOCommunicationParameter = _RPDO_COMM(x1402_RPDOCommunicationParameter),
    .o_1403_RPDOCommunicationParameter = _RPDO_COMM(x1403_RPDOCommunicationParameter),
    /* RPDO mapping (1600-1603) */
    .o_1600_RPDOMappingParameter = _PDO_MAP(x1600_RPDOMappingParameter),
    .o_1601_RPDOMappingParameter = _PDO_MAP(x1601_RPDOMappingParameter),
    .o_1602_RPDOMappingParameter = _PDO_MAP(x1602_RPDOMappingParameter),
    .o_1603_RPDOMappingParameter = _PDO_MAP(x1603_RPDOMappingParameter),
    /* TPDO comm (1800-1803) */
    .o_1800_TPDOCommunicationParameter = _TPDO_COMM(x1800_TPDOCommunicationParameter),
    .o_1801_TPDOCommunicationParameter = _TPDO_COMM(x1801_TPDOCommunicationParameter),
    .o_1802_TPDOCommunicationParameter = _TPDO_COMM(x1802_TPDOCommunicationParameter),
    .o_1803_TPDOCommunicationParameter = _TPDO_COMM(x1803_TPDOCommunicationParameter),
    /* TPDO mapping (1A00-1A03) */
    .o_1A00_TPDOMappingParameter = _PDO_MAP(x1A00_TPDOMappingParameter),
    .o_1A01_TPDOMappingParameter = _PDO_MAP(x1A01_TPDOMappingParameter),
    .o_1A02_TPDOMappingParameter = _PDO_MAP(x1A02_TPDOMappingParameter),
    .o_1A03_TPDOMappingParameter = _PDO_MAP(x1A03_TPDOMappingParameter),
    /* -----------------------------------------------------------------------
     * UC2 motor (0x2000-0x200A) — arrays of 4
     * ----------------------------------------------------------------------- */
    .o_2000_motor_target_position = _ARR4_I32(x2000_motor_target_position, ODA_SDO_RW | ODA_RPDO),
    .o_2001_motor_actual_position = _ARR4_I32(x2001_motor_actual_position, ODA_SDO_RW | ODA_TRPDO),
    .o_2002_motor_speed           = _ARR4_U32(x2002_motor_speed,           ODA_SDO_RW | ODA_RPDO),
    .o_2003_motor_command_word = {
        .dataOrig = &OD_RAM.x2003_motor_command_word,
        .attribute = ODA_SDO_RW | ODA_RPDO,
        .dataLength = 1
    },
    .o_2004_motor_status_word  = _ARR4_U8(x2004_motor_status_word,  ODA_SDO_RW | ODA_TRPDO),
    .o_2005_motor_enable       = _ARR4_U8(x2005_motor_enable,       ODA_SDO_RW | ODA_RPDO),
    .o_2006_motor_acceleration = _ARR4_U32(x2006_motor_acceleration, ODA_SDO_RW | ODA_RPDO),
    .o_2007_motor_is_absolute  = _ARR4_U8(x2007_motor_is_absolute,   ODA_SDO_RW | ODA_RPDO),
    .o_2008_motor_min_position = _ARR4_I32(x2008_motor_min_position, ODA_SDO_RW),
    .o_2009_motor_max_position = _ARR4_I32(x2009_motor_max_position, ODA_SDO_RW),
    .o_200A_motor_jerk         = _ARR4_U32(x200A_motor_jerk,         ODA_SDO_RW),
    .o_200B_motor_is_forever   = _ARR4_U8(x200B_motor_is_forever,    ODA_SDO_RW | ODA_RPDO),
    /* strobed sweep position latch (0x200C-0x200E) */
    .o_200C_motor_sync_position     = _ARR4_I32(x200C_motor_sync_position,     ODA_SDO_R | ODA_TPDO),
    .o_200D_motor_sync_count        = _ARR4_U16(x200D_motor_sync_count,        ODA_SDO_R | ODA_TPDO),
    .o_200E_motor_sync_latch_enable = _ARR4_U8 (x200E_motor_sync_latch_enable, ODA_SDO_RW),
    /* id of the motor or homing command that follows; the node takes and clears it */
    .o_200F_motor_command_id        = _ARR4_U8 (x200F_motor_command_id,        ODA_SDO_RW),
    /* -----------------------------------------------------------------------
     * UC2 homing (0x2010-0x2015)
     * ----------------------------------------------------------------------- */
    .o_2010_homing_command          = _ARR4_U8(x2010_homing_command,          ODA_SDO_RW | ODA_RPDO),
    .o_2011_homing_speed            = _ARR4_U32(x2011_homing_speed,           ODA_SDO_RW | ODA_RPDO),
    .o_2012_homing_direction        = _ARR4_U8(x2012_homing_direction,        ODA_SDO_RW | ODA_RPDO),
    .o_2013_homing_timeout          = _ARR4_U32(x2013_homing_timeout,         ODA_SDO_RW | ODA_RPDO),
    .o_2014_homing_endstop_release  = _ARR4_I32(x2014_homing_endstop_release, ODA_SDO_RW | ODA_RPDO),
    .o_2015_homing_endstop_polarity = _ARR4_U8(x2015_homing_endstop_polarity, ODA_SDO_RW | ODA_RPDO),
    /* Id of the command the status word 0x2004 belongs to: slave-pushed (TPDO) and
     * master-received (RPDO), like the status word itself (ODA_TRPDO). */
    .o_2017_motor_reported_id       = _ARR4_U8(x2017_motor_reported_id,       ODA_SDO_RW | ODA_TRPDO),
    /* -----------------------------------------------------------------------
     * UC2 TMC (0x2020-0x2027)
     * ----------------------------------------------------------------------- */
    .o_2020_tmc_microsteps          = _ARR4_U16(x2020_tmc_microsteps,          ODA_SDO_RW),
    .o_2021_tmc_rms_current         = _ARR4_U16(x2021_tmc_rms_current,         ODA_SDO_RW),
    .o_2022_tmc_stallguard_threshold= _ARR4_U8(x2022_tmc_stallguard_threshold, ODA_SDO_RW),
    .o_2023_tmc_coolstep_semin      = _ARR4_U8(x2023_tmc_coolstep_semin,       ODA_SDO_RW),
    .o_2024_tmc_coolstep_semax      = _ARR4_U8(x2024_tmc_coolstep_semax,       ODA_SDO_RW),
    .o_2025_tmc_blank_time          = _ARR4_U8(x2025_tmc_blank_time,           ODA_SDO_RW),
    .o_2026_tmc_toff                = _ARR4_U8(x2026_tmc_toff,                 ODA_SDO_RW),
    .o_2027_tmc_stall_count         = _ARR4_U32(x2027_tmc_stall_count,         ODA_SDO_R | ODA_TPDO),
    /* -----------------------------------------------------------------------
     * UC2 hard limits (0x2030-0x2032)
     * ----------------------------------------------------------------------- */
    .o_2030_hardlimit_command  = _ARR4_U8(x2030_hardlimit_command,  ODA_SDO_RW | ODA_RPDO),
    .o_2031_hardlimit_enabled  = _ARR4_U8(x2031_hardlimit_enabled,  ODA_SDO_RW | ODA_RPDO),
    .o_2032_hardlimit_polarity = _ARR4_U8(x2032_hardlimit_polarity, ODA_SDO_RW | ODA_RPDO),
    /* -----------------------------------------------------------------------
     * UC2 axis closed-loop feedback (0x2040-0x204B) — SDO-only
     * ----------------------------------------------------------------------- */
    .o_2040_axis_measured_steps       = _ARR4_I32(x2040_axis_measured_steps,       ODA_SDO_R),
    .o_2041_axis_position_error_steps = _ARR4_I32(x2041_axis_position_error_steps, ODA_SDO_R),
    .o_2042_axis_mode                 = _ARR4_U8 (x2042_axis_mode,                 ODA_SDO_RW),
    .o_2043_axis_health               = _ARR4_U8 (x2043_axis_health,               ODA_SDO_R),
    .o_2044_axis_fault                = _ARR4_U8 (x2044_axis_fault,                ODA_SDO_R),
    .o_2045_axis_reset                = _ARR4_U8 (x2045_axis_reset,                ODA_SDO_RW),
    .o_2046_axis_calibrated           = _ARR4_U8 (x2046_axis_calibrated,           ODA_SDO_R),
    .o_2047_axis_referenced           = _ARR4_U8 (x2047_axis_referenced,           ODA_SDO_R),
    .o_2048_axis_calibrate            = _ARR4_U8 (x2048_axis_calibrate,            ODA_SDO_RW),
    .o_2049_axis_counts_per_step_q16  = _ARR4_I32(x2049_axis_counts_per_step_q16,  ODA_SDO_RW),
    .o_204A_axis_backlash_steps       = _ARR4_I32(x204A_axis_backlash_steps,       ODA_SDO_RW),
    .o_204B_axis_raw_counts           = _ARR4_I32(x204B_axis_raw_counts,           ODA_SDO_R),
    /* -----------------------------------------------------------------------
     * UC2 laser (0x2100-0x2106)
     * ----------------------------------------------------------------------- */
    .o_2100_laser_pwm_value      = _ARR4_U16(x2100_laser_pwm_value,      ODA_SDO_RW | ODA_RPDO),
    .o_2101_laser_max_value      = _ARR4_U16(x2101_laser_max_value,      ODA_SDO_RW),
    .o_2102_laser_pwm_frequency  = _ARR4_U32(x2102_laser_pwm_frequency,  ODA_SDO_RW),
    .o_2103_laser_pwm_resolution = _ARR4_U8(x2103_laser_pwm_resolution,  ODA_SDO_RW),
    .o_2106_laser_safety_state = {
        .dataOrig = &OD_RAM.x2106_laser_safety_state,
        .attribute = ODA_SDO_RW | ODA_TPDO,
        .dataLength = 1
    },
    /* strobed sweep flash (0x2107-0x210A) */
    .o_2107_laser_strobe_enable   = _ARR4_U8 (x2107_laser_strobe_enable,   ODA_SDO_RW),
    .o_2108_laser_strobe_delay_us = _ARR4_U32(x2108_laser_strobe_delay_us, ODA_SDO_RW),
    .o_2109_laser_strobe_width_us = _ARR4_U32(x2109_laser_strobe_width_us, ODA_SDO_RW),
    .o_210A_laser_strobe_count    = _ARR4_U32(x210A_laser_strobe_count,    ODA_SDO_R),
    /* -----------------------------------------------------------------------
     * UC2 LED (0x2200-0x2203)
     * ----------------------------------------------------------------------- */
    .o_2200_led_array_mode = {
        .dataOrig = &OD_RAM.x2200_led_array_mode,
        .attribute = ODA_SDO_RW | ODA_RPDO,
        .dataLength = 1
    },
    .o_2201_led_brightness = {
        .dataOrig = &OD_RAM.x2201_led_brightness,
        .attribute = ODA_SDO_RW | ODA_RPDO,
        .dataLength = 1
    },
    .o_2202_led_uniform_colour = {
        .dataOrig = &OD_RAM.x2202_led_uniform_colour,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 4
    },
    .o_2203_led_pixel_count = {
        .dataOrig = &OD_RAM.x2203_led_pixel_count,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 2
    },
    /* 0x2210 — LED pixel data (DOMAIN — handled by OD extension callback) */
    .o_2210_led_pixel_data = {
        .dataOrig = NULL,
        .attribute = ODA_SDO_RW,
        .dataLength = 0
    },
    /* 0x2211 — LED single pixel (5 bytes: u16 index + u8 r + u8 g + u8 b).
       Slave registers an OD extension that calls LedController::setSingle(). */
    .o_2211_led_single_pixel = {
        .dataOrig = &OD_RAM.x2211_led_single_pixel[0],
        .attribute = ODA_SDO_RW,
        .dataLength = 5
    },
    /* 0x2212 — LED shape (5 bytes: u8 shape, u8 radius, u8 r, u8 g, u8 b).
       shape: 0 = rings (drawRings), 1 = circle (drawCircle).
       Slave registers an OD extension that dispatches to LedController. */
    .o_2212_led_shape = {
        .dataOrig = &OD_RAM.x2212_led_shape[0],
        .attribute = ODA_SDO_RW,
        .dataLength = 5
    },
    /* 0x2220 — LED pattern ID */
    .o_2220_led_pattern_id = {
        .dataOrig = &OD_RAM.x2220_led_pattern_id,
        .attribute = ODA_SDO_RW | ODA_RPDO,
        .dataLength = 1
    },
    /* 0x2221 — LED pattern speed */
    .o_2221_led_pattern_speed = {
        .dataOrig = &OD_RAM.x2221_led_pattern_speed,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 2
    },
    /* -----------------------------------------------------------------------
     * UC2 digital I/O (0x2300-0x2301) — arrays of 8
     * ----------------------------------------------------------------------- */
    .o_2300_digital_input_state    = _ARR8_U8(x2300_digital_input_state,    ODA_SDO_RW | ODA_TPDO),
    .o_2301_digital_output_command = _ARR8_U8(x2301_digital_output_command, ODA_SDO_RW | ODA_RPDO),
    /* 0x2310 — Analog inputs (8 x uint16) */
    .o_2310_analog_input_value = _ARR8_U16(x2310_analog_input_value, ODA_SDO_R | ODA_TPDO),
    /* -----------------------------------------------------------------------
     * UC2 collision detector (0x2330-0x2334) — GPIO slave only, SDO-only.
     * Values are never mapped to PDOs: config is written by the master via
     * SDO, the rolling mean is polled via SDO. Only the trip EVENT rides
     * TPDO2 (flags byte of 0x2300 sub 4).
     * ----------------------------------------------------------------------- */
    .o_2330_collision_reference = {
        .dataOrig = &OD_RAM.x2330_collision_reference,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 2
    },
    .o_2331_collision_threshold = {
        .dataOrig = &OD_RAM.x2331_collision_threshold,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 2
    },
    .o_2332_collision_sensitivity = {
        .dataOrig = &OD_RAM.x2332_collision_sensitivity,
        .attribute = ODA_SDO_RW,
        .dataLength = 1
    },
    .o_2333_collision_command = {
        .dataOrig = &OD_RAM.x2333_collision_command,
        .attribute = ODA_SDO_RW,
        .dataLength = 1
    },
    .o_2334_collision_mean = {
        .dataOrig = &OD_RAM.x2334_collision_mean,
        .attribute = ODA_SDO_R | ODA_MB,
        .dataLength = 2
    },
    .o_2335_collision_mode = {
        .dataOrig = &OD_RAM.x2335_collision_mode,
        .attribute = ODA_SDO_RW,
        .dataLength = 1
    },
    .o_2336_collision_sigma = {
        .dataOrig = &OD_RAM.x2336_collision_sigma,
        .attribute = ODA_SDO_R | ODA_MB,
        .dataLength = 2
    },
    /* 0x2340 — Encoder position (4 x int32) */
    .o_2340_encoder_position = _ARR4_I32(x2340_encoder_position, ODA_SDO_RW | ODA_TPDO),
    /* -----------------------------------------------------------------------
     * UC2 generic I2C passthrough (0x2350-0x2354) — GPIO slave only.
     * Master writes a command blob to 0x2350, pulses 0x2351, polls 0x2352,
     * then reads 0x2353/0x2354. All SDO-only; never mapped to PDOs.
     * ----------------------------------------------------------------------- */
    .o_2350_i2c_command = {
        .dataOrig = &OD_RAM.x2350_i2c_command[0],
        .attribute = ODA_SDO_RW,
        .dataLength = sizeof(OD_RAM.x2350_i2c_command)
    },
    .o_2351_i2c_trigger = {
        .dataOrig = &OD_RAM.x2351_i2c_trigger,
        .attribute = ODA_SDO_RW,
        .dataLength = 1
    },
    .o_2352_i2c_status = {
        .dataOrig = &OD_RAM.x2352_i2c_status,
        .attribute = ODA_SDO_R,
        .dataLength = 1
    },
    .o_2353_i2c_response = {
        .dataOrig = &OD_RAM.x2353_i2c_response[0],
        .attribute = ODA_SDO_R,
        .dataLength = sizeof(OD_RAM.x2353_i2c_response)
    },
    .o_2354_i2c_resp_len = {
        .dataOrig = &OD_RAM.x2354_i2c_resp_len,
        .attribute = ODA_SDO_R,
        .dataLength = 1
    },
    /* -----------------------------------------------------------------------
     * UC2 galvo (0x2600-0x260F)
     * ----------------------------------------------------------------------- */
    .o_2600_galvo_target_position = _ARR2_I32(x2600_galvo_target_position, ODA_SDO_RW | ODA_RPDO),
    .o_2601_galvo_actual_position = _ARR2_I32(x2601_galvo_actual_position, ODA_SDO_RW | ODA_TPDO),
    .o_2602_galvo_command_word = {
        .dataOrig = &OD_RAM.x2602_galvo_command_word,
        .attribute = ODA_SDO_RW | ODA_RPDO,
        .dataLength = 1
    },
    .o_2603_galvo_status_word = {
        .dataOrig = &OD_RAM.x2603_galvo_status_word,
        .attribute = ODA_SDO_RW | ODA_TPDO,
        .dataLength = 1
    },
    .o_2604_galvo_scan_speed = {
        .dataOrig = &OD_RAM.x2604_galvo_scan_speed,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 4
    },
    .o_2605_galvo_n_steps_line = {
        .dataOrig = &OD_RAM.x2605_galvo_n_steps_line,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 2
    },
    .o_2606_galvo_n_steps_pixel = {
        .dataOrig = &OD_RAM.x2606_galvo_n_steps_pixel,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 2
    },
    .o_2607_galvo_d_steps_line = {
        .dataOrig = &OD_RAM.x2607_galvo_d_steps_line,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 2
    },
    .o_2608_galvo_d_steps_pixel = {
        .dataOrig = &OD_RAM.x2608_galvo_d_steps_pixel,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 2
    },
    .o_2609_galvo_t_pre_us = {
        .dataOrig = &OD_RAM.x2609_galvo_t_pre_us,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 2
    },
    .o_260A_galvo_t_post_us = {
        .dataOrig = &OD_RAM.x260A_galvo_t_post_us,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 2
    },
    .o_260B_galvo_x_start = {
        .dataOrig = &OD_RAM.x260B_galvo_x_start,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 4
    },
    .o_260C_galvo_y_start = {
        .dataOrig = &OD_RAM.x260C_galvo_y_start,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 4
    },
    .o_260D_galvo_x_step = {
        .dataOrig = &OD_RAM.x260D_galvo_x_step,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 4
    },
    .o_260E_galvo_y_step = {
        .dataOrig = &OD_RAM.x260E_galvo_y_step,
        .attribute = ODA_SDO_RW | ODA_RPDO | ODA_MB,
        .dataLength = 4
    },
    .o_260F_galvo_camera_trigger_mode = {
        .dataOrig = &OD_RAM.x260F_galvo_camera_trigger_mode,
        .attribute = ODA_SDO_RW | ODA_RPDO,
        .dataLength = 1
    },
    /* 0x2610 — galvo arbitrary points (DOMAIN — handled by OD extension callback) */
    .o_2610_galvo_points_data = {
        .dataOrig = NULL,
        .attribute = ODA_SDO_RW,
        .dataLength = 0
    },
    /* 0x2611 — galvo circle (ring) parameters, 13 x int32 (sub-indices: GalvoCircleSub) */
    .o_2611_galvo_circle = {
        .dataOrig0 = &sub0_13,
        .dataOrig  = &OD_RAM.x2611_galvo_circle[0],
        .attribute0 = ODA_SDO_R,
        .attribute   = ODA_SDO_RW | ODA_MB,
        .dataElementLength = 4,
        .dataElementSizeof = sizeof(int32_t)
    },
    /* -----------------------------------------------------------------------
     * UC2 system (0x2500-0x250A)
     * ----------------------------------------------------------------------- */
    .o_2500_firmware_version_string = {
        .dataOrig = &OD_RAM.x2500_firmware_version_string[0],
        .attribute = ODA_SDO_R | ODA_STR,
        .dataLength = sizeof(OD_RAM.x2500_firmware_version_string)
    },
    .o_2501_board_name = {
        .dataOrig = &OD_RAM.x2501_board_name[0],
        .attribute = ODA_SDO_R | ODA_STR,
        .dataLength = sizeof(OD_RAM.x2501_board_name)
    },
    .o_2503_uptime_seconds = {
        .dataOrig = &OD_RAM.x2503_uptime_seconds,
        .attribute = ODA_SDO_R | ODA_TPDO | ODA_MB,
        .dataLength = 4
    },
    .o_2504_free_heap_bytes = {
        .dataOrig = &OD_RAM.x2504_free_heap_bytes,
        .attribute = ODA_SDO_R | ODA_MB,
        .dataLength = 4
    },
    .o_2505_can_error_counter = {
        .dataOrig = &OD_RAM.x2505_can_error_counter,
        .attribute = ODA_SDO_R | ODA_MB,
        .dataLength = 4
    },
    .o_2507_reboot_command = {
        .dataOrig = &OD_RAM.x2507_reboot_command,
        .attribute = ODA_SDO_RW,
        .dataLength = 1
    },
    .o_2508_build_timestamp = {
        .dataOrig = &OD_RAM.x2508_build_timestamp[0],
        .attribute = ODA_SDO_R | ODA_STR,
        .dataLength = sizeof(OD_RAM.x2508_build_timestamp)
    },
    .o_2509_mac_address = {
        .dataOrig = &OD_RAM.x2509_mac_address[0],
        .attribute = ODA_SDO_R | ODA_STR,
        .dataLength = sizeof(OD_RAM.x2509_mac_address)
    },
    .o_250A_commanded_node_id = {
        .dataOrig = &OD_RAM.x250A_commanded_node_id,
        .attribute = ODA_SDO_RW,
        .dataLength = 1
    },
    .o_250B_protocol = {
        .dataOrig = &OD_RAM.x250B_protocol,
        .attribute = ODA_SDO_R,
        .dataLength = 1
    },
    /* -----------------------------------------------------------------------
     * UC2 LED panel display (0x2A00-0x2A01), node 32. The master writes the display
     * object as JSON text to 0x2A00 (DOMAIN, at most 1000 bytes; the panel node's
     * OD extension queues it) and reads the state word 0x2A01.
     * ----------------------------------------------------------------------- */
    .o_2A00_display_json = {
        .dataOrig = NULL,
        .attribute = ODA_SDO_W,
        .dataLength = 0
    },
    .o_2A01_display_state = {
        .dataOrig = &OD_RAM.x2A01_display_state,
        .attribute = ODA_SDO_R | ODA_MB,
        .dataLength = 4
    },
    /* -----------------------------------------------------------------------
     * UC2 OTA (0x2F00-0x2F05)
     * 0x2F00 is a DOMAIN — no RAM backing; OD extension callback streams to flash
     * ----------------------------------------------------------------------- */
    .o_2F00_ota_firmware_data = {
        .dataOrig = NULL,
        .attribute = ODA_SDO_RW,
        .dataLength = 0
    },
    .o_2F01_ota_firmware_size = {
        .dataOrig = &OD_RAM.x2F01_ota_firmware_size,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 4
    },
    .o_2F02_ota_firmware_crc32 = {
        .dataOrig = &OD_RAM.x2F02_ota_firmware_crc32,
        .attribute = ODA_SDO_RW | ODA_MB,
        .dataLength = 4
    },
    .o_2F03_ota_status = {
        .dataOrig = &OD_RAM.x2F03_ota_status,
        .attribute = ODA_SDO_RW | ODA_TPDO,
        .dataLength = 1
    },
    .o_2F04_ota_bytes_received = {
        .dataOrig = &OD_RAM.x2F04_ota_bytes_received,
        .attribute = ODA_SDO_RW | ODA_TPDO | ODA_MB,
        .dataLength = 4
    },
    .o_2F05_ota_error_code = {
        .dataOrig = &OD_RAM.x2F05_ota_error_code,
        .attribute = ODA_SDO_RW | ODA_TPDO,
        .dataLength = 1
    },};

/*******************************************************************************
 * Object Dictionary list — must be sorted by ascending index
 ******************************************************************************/
static OD_ATTR_OD OD_entry_t ODList[] = {
    /* CiA 301 communication */
    {0x1000, 0x01, ODT_VAR, &ODObjs.o_1000_deviceType,               NULL},
    {0x1001, 0x01, ODT_VAR, &ODObjs.o_1001_errorRegister,            NULL},
    {0x1003, 0x11, ODT_ARR, &ODObjs.o_1003_pre_definedErrorField,    NULL},
    {0x1005, 0x01, ODT_VAR, &ODObjs.o_1005_COB_ID_SYNCMessage,       NULL},
    {0x1006, 0x01, ODT_VAR, &ODObjs.o_1006_communicationCyclePeriod, NULL},
    {0x1007, 0x01, ODT_VAR, &ODObjs.o_1007_synchronousWindowLength,  NULL},
    {0x1010, 0x05, ODT_ARR, &ODObjs.o_1010_storeParameters,          NULL},
    {0x1011, 0x05, ODT_ARR, &ODObjs.o_1011_restoreDefaultParameters, NULL},
    {0x1012, 0x01, ODT_VAR, &ODObjs.o_1012_COB_IDTimeStampObject,    NULL},
    {0x1014, 0x01, ODT_VAR, &ODObjs.o_1014_COB_ID_EMCY,              NULL},
    {0x1015, 0x01, ODT_VAR, &ODObjs.o_1015_inhibitTimeEMCY,          NULL},
    {0x1016, 0x09, ODT_ARR, &ODObjs.o_1016_consumerHeartbeatTime,    NULL},
    {0x1017, 0x01, ODT_VAR, &ODObjs.o_1017_producerHeartbeatTime,    NULL},
    {0x1018, 0x05, ODT_REC, &ODObjs.o_1018_identity,                 NULL},
    {0x1019, 0x01, ODT_VAR, &ODObjs.o_1019_synchronousCounterOverflowValue, NULL},
    {0x1200, 0x03, ODT_REC, &ODObjs.o_1200_SDOServerParameter,       NULL},
    {0x1280, 0x04, ODT_REC, &ODObjs.o_1280_SDOClientParameter,       NULL},
    /* RPDOs */
    {0x1400, 0x04, ODT_REC, &ODObjs.o_1400_RPDOCommunicationParameter, NULL},
    {0x1401, 0x04, ODT_REC, &ODObjs.o_1401_RPDOCommunicationParameter, NULL},
    {0x1402, 0x04, ODT_REC, &ODObjs.o_1402_RPDOCommunicationParameter, NULL},
    {0x1403, 0x04, ODT_REC, &ODObjs.o_1403_RPDOCommunicationParameter, NULL},
    {0x1600, 0x09, ODT_REC, &ODObjs.o_1600_RPDOMappingParameter,       NULL},
    {0x1601, 0x09, ODT_REC, &ODObjs.o_1601_RPDOMappingParameter,       NULL},
    {0x1602, 0x09, ODT_REC, &ODObjs.o_1602_RPDOMappingParameter,       NULL},
    {0x1603, 0x09, ODT_REC, &ODObjs.o_1603_RPDOMappingParameter,       NULL},
    /* TPDOs */
    {0x1800, 0x06, ODT_REC, &ODObjs.o_1800_TPDOCommunicationParameter, NULL},
    {0x1801, 0x06, ODT_REC, &ODObjs.o_1801_TPDOCommunicationParameter, NULL},
    {0x1802, 0x06, ODT_REC, &ODObjs.o_1802_TPDOCommunicationParameter, NULL},
    {0x1803, 0x06, ODT_REC, &ODObjs.o_1803_TPDOCommunicationParameter, NULL},
    {0x1A00, 0x09, ODT_REC, &ODObjs.o_1A00_TPDOMappingParameter,       NULL},
    {0x1A01, 0x09, ODT_REC, &ODObjs.o_1A01_TPDOMappingParameter,       NULL},
    {0x1A02, 0x09, ODT_REC, &ODObjs.o_1A02_TPDOMappingParameter,       NULL},
    {0x1A03, 0x09, ODT_REC, &ODObjs.o_1A03_TPDOMappingParameter,       NULL},
    /* UC2 motor */
    {0x2000, 0x05, ODT_ARR, &ODObjs.o_2000_motor_target_position,      NULL},
    {0x2001, 0x05, ODT_ARR, &ODObjs.o_2001_motor_actual_position,      NULL},
    {0x2002, 0x05, ODT_ARR, &ODObjs.o_2002_motor_speed,                NULL},
    {0x2003, 0x01, ODT_VAR, &ODObjs.o_2003_motor_command_word,         NULL},
    {0x2004, 0x05, ODT_ARR, &ODObjs.o_2004_motor_status_word,          NULL},
    {0x2005, 0x05, ODT_ARR, &ODObjs.o_2005_motor_enable,               NULL},
    {0x2006, 0x05, ODT_ARR, &ODObjs.o_2006_motor_acceleration,         NULL},
    {0x2007, 0x05, ODT_ARR, &ODObjs.o_2007_motor_is_absolute,          NULL},
    {0x2008, 0x05, ODT_ARR, &ODObjs.o_2008_motor_min_position,         NULL},
    {0x2009, 0x05, ODT_ARR, &ODObjs.o_2009_motor_max_position,         NULL},
    {0x200A, 0x05, ODT_ARR, &ODObjs.o_200A_motor_jerk,                 NULL},
    {0x200B, 0x05, ODT_ARR, &ODObjs.o_200B_motor_is_forever,            NULL},
    {0x200C, 0x05, ODT_ARR, &ODObjs.o_200C_motor_sync_position,         NULL},
    {0x200D, 0x05, ODT_ARR, &ODObjs.o_200D_motor_sync_count,            NULL},
    {0x200E, 0x05, ODT_ARR, &ODObjs.o_200E_motor_sync_latch_enable,     NULL},
    {0x200F, 0x05, ODT_ARR, &ODObjs.o_200F_motor_command_id,            NULL},
    /* UC2 homing */
    {0x2010, 0x05, ODT_ARR, &ODObjs.o_2010_homing_command,             NULL},
    {0x2011, 0x05, ODT_ARR, &ODObjs.o_2011_homing_speed,               NULL},
    {0x2012, 0x05, ODT_ARR, &ODObjs.o_2012_homing_direction,           NULL},
    {0x2013, 0x05, ODT_ARR, &ODObjs.o_2013_homing_timeout,             NULL},
    {0x2014, 0x05, ODT_ARR, &ODObjs.o_2014_homing_endstop_release,     NULL},
    {0x2015, 0x05, ODT_ARR, &ODObjs.o_2015_homing_endstop_polarity,    NULL},
    {0x2017, 0x05, ODT_ARR, &ODObjs.o_2017_motor_reported_id,          NULL},
    /* UC2 TMC */
    {0x2020, 0x05, ODT_ARR, &ODObjs.o_2020_tmc_microsteps,              NULL},
    {0x2021, 0x05, ODT_ARR, &ODObjs.o_2021_tmc_rms_current,            NULL},
    {0x2022, 0x05, ODT_ARR, &ODObjs.o_2022_tmc_stallguard_threshold,   NULL},
    {0x2023, 0x05, ODT_ARR, &ODObjs.o_2023_tmc_coolstep_semin,         NULL},
    {0x2024, 0x05, ODT_ARR, &ODObjs.o_2024_tmc_coolstep_semax,         NULL},
    {0x2025, 0x05, ODT_ARR, &ODObjs.o_2025_tmc_blank_time,             NULL},
    {0x2026, 0x05, ODT_ARR, &ODObjs.o_2026_tmc_toff,                   NULL},
    {0x2027, 0x05, ODT_ARR, &ODObjs.o_2027_tmc_stall_count,            NULL},
    /* UC2 hard limits */
    {0x2030, 0x05, ODT_ARR, &ODObjs.o_2030_hardlimit_command,          NULL},
    {0x2031, 0x05, ODT_ARR, &ODObjs.o_2031_hardlimit_enabled,          NULL},
    {0x2032, 0x05, ODT_ARR, &ODObjs.o_2032_hardlimit_polarity,         NULL},
    /* UC2 axis closed-loop feedback (0x2040-0x204B) */
    {0x2040, 0x05, ODT_ARR, &ODObjs.o_2040_axis_measured_steps,        NULL},
    {0x2041, 0x05, ODT_ARR, &ODObjs.o_2041_axis_position_error_steps,  NULL},
    {0x2042, 0x05, ODT_ARR, &ODObjs.o_2042_axis_mode,                  NULL},
    {0x2043, 0x05, ODT_ARR, &ODObjs.o_2043_axis_health,                NULL},
    {0x2044, 0x05, ODT_ARR, &ODObjs.o_2044_axis_fault,                 NULL},
    {0x2045, 0x05, ODT_ARR, &ODObjs.o_2045_axis_reset,                 NULL},
    {0x2046, 0x05, ODT_ARR, &ODObjs.o_2046_axis_calibrated,            NULL},
    {0x2047, 0x05, ODT_ARR, &ODObjs.o_2047_axis_referenced,            NULL},
    {0x2048, 0x05, ODT_ARR, &ODObjs.o_2048_axis_calibrate,             NULL},
    {0x2049, 0x05, ODT_ARR, &ODObjs.o_2049_axis_counts_per_step_q16,   NULL},
    {0x204A, 0x05, ODT_ARR, &ODObjs.o_204A_axis_backlash_steps,        NULL},
    {0x204B, 0x05, ODT_ARR, &ODObjs.o_204B_axis_raw_counts,            NULL},
    /* UC2 laser */
    {0x2100, 0x05, ODT_ARR, &ODObjs.o_2100_laser_pwm_value,            NULL},
    {0x2101, 0x05, ODT_ARR, &ODObjs.o_2101_laser_max_value,            NULL},
    {0x2102, 0x05, ODT_ARR, &ODObjs.o_2102_laser_pwm_frequency,        NULL},
    {0x2103, 0x05, ODT_ARR, &ODObjs.o_2103_laser_pwm_resolution,       NULL},
    {0x2106, 0x01, ODT_VAR, &ODObjs.o_2106_laser_safety_state,         NULL},
    {0x2107, 0x05, ODT_ARR, &ODObjs.o_2107_laser_strobe_enable,        NULL},
    {0x2108, 0x05, ODT_ARR, &ODObjs.o_2108_laser_strobe_delay_us,      NULL},
    {0x2109, 0x05, ODT_ARR, &ODObjs.o_2109_laser_strobe_width_us,      NULL},
    {0x210A, 0x05, ODT_ARR, &ODObjs.o_210A_laser_strobe_count,         NULL},
    /* UC2 LED */
    {0x2200, 0x01, ODT_VAR, &ODObjs.o_2200_led_array_mode,             NULL},
    {0x2201, 0x01, ODT_VAR, &ODObjs.o_2201_led_brightness,             NULL},
    {0x2202, 0x01, ODT_VAR, &ODObjs.o_2202_led_uniform_colour,         NULL},
    {0x2203, 0x01, ODT_VAR, &ODObjs.o_2203_led_pixel_count,            NULL},
    {0x2210, 0x01, ODT_VAR, &ODObjs.o_2210_led_pixel_data,             NULL},
    {0x2211, 0x01, ODT_VAR, &ODObjs.o_2211_led_single_pixel,           NULL},
    {0x2212, 0x01, ODT_VAR, &ODObjs.o_2212_led_shape,                  NULL},
    {0x2220, 0x01, ODT_VAR, &ODObjs.o_2220_led_pattern_id,             NULL},
    {0x2221, 0x01, ODT_VAR, &ODObjs.o_2221_led_pattern_speed,          NULL},
    /* UC2 digital I/O */
    {0x2300, 0x09, ODT_ARR, &ODObjs.o_2300_digital_input_state,        NULL},
    {0x2301, 0x09, ODT_ARR, &ODObjs.o_2301_digital_output_command,     NULL},
    /* UC2 analog I/O */
    {0x2310, 0x09, ODT_ARR, &ODObjs.o_2310_analog_input_value,         NULL},
    /* UC2 collision detector (GPIO slave) */
    {0x2330, 0x01, ODT_VAR, &ODObjs.o_2330_collision_reference,        NULL},
    {0x2331, 0x01, ODT_VAR, &ODObjs.o_2331_collision_threshold,        NULL},
    {0x2332, 0x01, ODT_VAR, &ODObjs.o_2332_collision_sensitivity,      NULL},
    {0x2333, 0x01, ODT_VAR, &ODObjs.o_2333_collision_command,          NULL},
    {0x2334, 0x01, ODT_VAR, &ODObjs.o_2334_collision_mean,             NULL},
    {0x2335, 0x01, ODT_VAR, &ODObjs.o_2335_collision_mode,             NULL},
    {0x2336, 0x01, ODT_VAR, &ODObjs.o_2336_collision_sigma,            NULL},
    /* UC2 encoder */
    {0x2340, 0x05, ODT_ARR, &ODObjs.o_2340_encoder_position,           NULL},
    /* UC2 generic I2C passthrough (GPIO slave) */
    {0x2350, 0x01, ODT_VAR, &ODObjs.o_2350_i2c_command,                NULL},
    {0x2351, 0x01, ODT_VAR, &ODObjs.o_2351_i2c_trigger,                NULL},
    {0x2352, 0x01, ODT_VAR, &ODObjs.o_2352_i2c_status,                 NULL},
    {0x2353, 0x01, ODT_VAR, &ODObjs.o_2353_i2c_response,               NULL},
    {0x2354, 0x01, ODT_VAR, &ODObjs.o_2354_i2c_resp_len,               NULL},
    /* UC2 system — MUST stay sorted before 0x2600 (CANopenNode OD_find is binary search) */
    {0x2500, 0x01, ODT_VAR, &ODObjs.o_2500_firmware_version_string,    NULL},
    {0x2501, 0x01, ODT_VAR, &ODObjs.o_2501_board_name,                 NULL},
    {0x2503, 0x01, ODT_VAR, &ODObjs.o_2503_uptime_seconds,             NULL},
    {0x2504, 0x01, ODT_VAR, &ODObjs.o_2504_free_heap_bytes,            NULL},
    {0x2505, 0x01, ODT_VAR, &ODObjs.o_2505_can_error_counter,          NULL},
    {0x2507, 0x01, ODT_VAR, &ODObjs.o_2507_reboot_command,             NULL},
    {0x2508, 0x01, ODT_VAR, &ODObjs.o_2508_build_timestamp,            NULL},
    {0x2509, 0x01, ODT_VAR, &ODObjs.o_2509_mac_address,                NULL},
    {0x250A, 0x01, ODT_VAR, &ODObjs.o_250A_commanded_node_id,          NULL},
    {0x250B, 0x01, ODT_VAR, &ODObjs.o_250B_protocol,                   NULL},
    /* UC2 galvo */
    {0x2600, 0x03, ODT_ARR, &ODObjs.o_2600_galvo_target_position,      NULL},
    {0x2601, 0x03, ODT_ARR, &ODObjs.o_2601_galvo_actual_position,      NULL},
    {0x2602, 0x01, ODT_VAR, &ODObjs.o_2602_galvo_command_word,         NULL},
    {0x2603, 0x01, ODT_VAR, &ODObjs.o_2603_galvo_status_word,          NULL},
    {0x2604, 0x01, ODT_VAR, &ODObjs.o_2604_galvo_scan_speed,           NULL},
    {0x2605, 0x01, ODT_VAR, &ODObjs.o_2605_galvo_n_steps_line,         NULL},
    {0x2606, 0x01, ODT_VAR, &ODObjs.o_2606_galvo_n_steps_pixel,        NULL},
    {0x2607, 0x01, ODT_VAR, &ODObjs.o_2607_galvo_d_steps_line,         NULL},
    {0x2608, 0x01, ODT_VAR, &ODObjs.o_2608_galvo_d_steps_pixel,        NULL},
    {0x2609, 0x01, ODT_VAR, &ODObjs.o_2609_galvo_t_pre_us,             NULL},
    {0x260A, 0x01, ODT_VAR, &ODObjs.o_260A_galvo_t_post_us,            NULL},
    {0x260B, 0x01, ODT_VAR, &ODObjs.o_260B_galvo_x_start,              NULL},
    {0x260C, 0x01, ODT_VAR, &ODObjs.o_260C_galvo_y_start,              NULL},
    {0x260D, 0x01, ODT_VAR, &ODObjs.o_260D_galvo_x_step,               NULL},
    {0x260E, 0x01, ODT_VAR, &ODObjs.o_260E_galvo_y_step,               NULL},
    {0x260F, 0x01, ODT_VAR, &ODObjs.o_260F_galvo_camera_trigger_mode,  NULL},
    {0x2610, 0x01, ODT_VAR, &ODObjs.o_2610_galvo_points_data,          NULL},
    {0x2611, 0x0E, ODT_ARR, &ODObjs.o_2611_galvo_circle,               NULL},
    /* UC2 LED panel display */
    {0x2A00, 0x01, ODT_VAR, &ODObjs.o_2A00_display_json,                NULL},
    {0x2A01, 0x01, ODT_VAR, &ODObjs.o_2A01_display_state,               NULL},
    /* UC2 OTA */
    {0x2F00, 0x01, ODT_VAR, &ODObjs.o_2F00_ota_firmware_data,           NULL},
    {0x2F01, 0x01, ODT_VAR, &ODObjs.o_2F01_ota_firmware_size,           NULL},
    {0x2F02, 0x01, ODT_VAR, &ODObjs.o_2F02_ota_firmware_crc32,          NULL},
    {0x2F03, 0x01, ODT_VAR, &ODObjs.o_2F03_ota_status,                  NULL},
    {0x2F04, 0x01, ODT_VAR, &ODObjs.o_2F04_ota_bytes_received,          NULL},
    {0x2F05, 0x01, ODT_VAR, &ODObjs.o_2F05_ota_error_code,              NULL},
    {0x0000, 0x00, 0,       NULL,                                       NULL}  /* terminator */
};

static OD_t _OD = {
    (sizeof(ODList) / sizeof(ODList[0])) - 1,
    &ODList[0]
};

OD_t *OD = &_OD;

#pragma once

#ifdef LASER_CONTROLLER
__attribute__ ((unused)) static const  char* laser_act_endpoint = "/laser_act";
__attribute__ ((unused)) static const  char* laser_get_endpoint = "/laser_get";
#endif

__attribute__ ((unused)) static const  char* tmc_act_endpoint = "/tmc_act";
__attribute__ ((unused)) static const  char* tmc_get_endpoint = "/tmc_get";

__attribute__ ((unused)) static const  char* state_act_endpoint = "/state_act";
__attribute__ ((unused)) static const  char* state_get_endpoint = "/state_get";
__attribute__ ((unused)) static const  char* state_busy_endpoint = "/b";

#ifdef MOTOR_CONTROLLER
__attribute__ ((unused)) static const  char* motor_act_endpoint = "/motor_act";
__attribute__ ((unused)) static const  char* motor_get_endpoint = "/motor_get";
__attribute__ ((unused)) static const  char* motor_setcalibration_endpoint = "/motor_setcalibration";
#endif

__attribute__ ((unused)) static const  char* galvo_act_endpoint = "/galvo_act";
__attribute__ ((unused)) static const  char* galvo_get_endpoint = "/galvo_get";

__attribute__ ((unused)) static const  char* config_act_endpoint = "/config_act";
__attribute__ ((unused)) static const  char* config_get_endpoint = "/config_get";
__attribute__ ((unused)) static const  char* config_set_endpoint = "/config_set";
__attribute__ ((unused)) static const  char* config_reset_endpoint = "/config_reset";

#ifdef HOME_MOTOR
__attribute__ ((unused)) static const  char* home_act_endpoint = "/home_act";
__attribute__ ((unused)) static const  char* home_get_endpoint = "/home_get";
#endif

#ifdef I2C_MASTER
__attribute__ ((unused)) static const  char* i2c_act_endpoint = "/i2c_act";
__attribute__ ((unused)) static const  char* i2c_get_endpoint = "/i2c_get";
#endif

#ifdef CAN_BUS_ENABLED
__attribute__ ((unused)) static const  char* can_act_endpoint = "/can_act";
__attribute__ ((unused)) static const  char* can_get_endpoint = "/can_get";
#endif

#ifdef ENCODER_CONTROLLER
__attribute__ ((unused)) static const  char* encoder_act_endpoint = "/encoder_act";
__attribute__ ((unused)) static const  char* encoder_get_endpoint = "/encoder_get";
#endif
#ifdef LINEAR_ENCODER_CONTROLLER
__attribute__ ((unused)) static const  char* linearencoder_act_endpoint = "/linearencoder_act";
__attribute__ ((unused)) static const  char* linearencoder_get_endpoint = "/linearencoder_get";
#endif
#ifdef DAC_CONTROLLER
__attribute__ ((unused)) static const  char* dac_act_endpoint = "/dac_act";
__attribute__ ((unused)) static const  char* dac_get_endpoint = "/dac_get";
#endif
#ifdef ANALOG_OUT_CONTROLLER
__attribute__ ((unused)) static const  char* analogout_act_endpoint = "/analogout_act";
__attribute__ ((unused)) static const  char* analogout_get_endpoint = "/analogout_get";
#endif
// Digital I/O endpoint strings are always defined — DeviceRouter routes
// /digitalout_act / /digitalin_get on builds without a local
// DIGITAL_*_CONTROLLER too (they forward to a remote GPIO slave via SDO).
__attribute__ ((unused)) static const  char* digitalout_act_endpoint = "/digitalout_act";
__attribute__ ((unused)) static const  char* digitalout_get_endpoint = "/digitalout_get";
__attribute__ ((unused)) static const  char* digitalin_act_endpoint = "/digitalin_act";
__attribute__ ((unused)) static const  char* digitalin_get_endpoint = "/digitalin_get";
// GPIO-slave collision detector — local on the GPIO slave, SDO-forwarded on
// the master (see DeviceRouter::handleGpioAct/Get).
__attribute__ ((unused)) static const  char* gpio_act_endpoint = "/gpio_act";
__attribute__ ((unused)) static const  char* gpio_get_endpoint = "/gpio_get";
// Generic I2C passthrough on the GPIO slave — one transaction per /i2c_act
// (write / optional delay / read); /i2c_get re-reads the last response.
// See DeviceRouter::handleI2cAct/Get and I2cBridge.
__attribute__ ((unused)) static const  char* i2c_act_endpoint = "/i2c_act";
__attribute__ ((unused)) static const  char* i2c_get_endpoint = "/i2c_get";
// PTZ keyboard bridge — local-only debug/config on the PTZ bridge node
// (see PtzKeyboard::act/get).
__attribute__ ((unused)) static const  char* ptz_act_endpoint = "/ptz_act";
__attribute__ ((unused)) static const  char* ptz_get_endpoint = "/ptz_get";

#ifdef JOYSTICK_USBHOST_PROVIDER
// DS4-over-USB-OTG joystick bridge — local-only speed-scaling config on the
// joystick bridge node (see JoystickRouter::act/get).
__attribute__ ((unused)) static const  char* joystick_act_endpoint = "/joystick_act";
__attribute__ ((unused)) static const  char* joystick_get_endpoint = "/joystick_get";
#endif
#ifdef LED_CONTROLLER
__attribute__ ((unused)) static const  char* ledarr_act_endpoint = "/ledarr_act";
__attribute__ ((unused)) static const  char* ledarr_get_endpoint = "/ledarr_get";
#endif

// Status indicator (on-board NeoPixel) and beeper for the FRAME / CAN HAT.
// These are local-only signalling interfaces; independent from /ledarr_act.
__attribute__ ((unused)) static const  char* signal_act_endpoint = "/signal_act";
__attribute__ ((unused)) static const  char* signal_get_endpoint = "/signal_get";
__attribute__ ((unused)) static const  char* indicator_act_endpoint = "/indicator_act"; // alias for /signal_act
__attribute__ ((unused)) static const  char* buzzer_act_endpoint = "/buzzer_act";
#ifdef MESSAGE_CONTROLLER
__attribute__ ((unused)) static const  char* message_act_endpoint = "/message_act";
__attribute__ ((unused)) static const  char* message_get_endpoint = "/message_get";
#endif
#ifdef ANALOG_IN_CONTROLLER
__attribute__ ((unused)) static const  char* readanalogin_act_endpoint = "/readanalogin_act";
__attribute__ ((unused)) static const  char* readanalogin_get_endpoint = "/readanalogin_get";
#endif
#ifdef PID_CONTROLLER
__attribute__ ((unused)) static const  char* PID_act_endpoint = "/PID_act";
__attribute__ ((unused)) static const  char* PID_get_endpoint = "/PID_get";
#endif
__attribute__ ((unused)) static const  char* reset_nv_flash_endpoint = "/resetnv";
// OTA-over-CAN start command (used by DeviceRouter; not an HTTP endpoint).
__attribute__ ((unused)) static const  char* ota_start_endpoint = "/ota_start";
#ifdef BLUETOOTH
__attribute__ ((unused)) static const  char* bt_disconnect_endpoint = "/bt_disconnect";
__attribute__ ((unused)) static const  char* bt_scan_endpoint = "/bt_scan";
__attribute__ ((unused)) static const  char* bt_connect_endpoint = "/bt_connect";
__attribute__ ((unused)) static const  char* bt_remove_endpoint = "/bt_remove";
__attribute__ ((unused)) static const  char* bt_paireddevices_endpoint = "/bt_paireddevices";
#endif

__attribute__ ((unused)) static const  char* modules_get_endpoint = "/modules_get";

// QID tracking endpoints
__attribute__ ((unused)) static const  char* qid_state_endpoint = "/qid_state";
__attribute__ ((unused)) static const  char* qid_pause_endpoint = "/qid_pause";
__attribute__ ((unused)) static const  char* qid_resume_endpoint = "/qid_resume";

#ifdef HEAT_CONTROLLER
__attribute__ ((unused)) static const  char* heat_act_endpoint = "/heat_act";
__attribute__ ((unused)) static const  char* heat_get_endpoint = "/heat_get";
__attribute__ ((unused)) static const char* ds18b20_act_endpoint = "/ds18b20_act";
__attribute__ ((unused)) static const char* ds18b20_get_endpoint = "/ds18b20_get";
#endif

// Chassis-cooling endpoints (TMP102 + MCP4017 + tacho) and the illumination
// board's NTC heat-sink monitoring, which shares /temp_get and /temp_act.
#if defined(FAN_CONTROLLER) || defined(TMP102_CONTROLLER) || defined(THERMAL_CONTROLLER)
__attribute__ ((unused)) static const  char* temp_get_endpoint = "/temp_get";
__attribute__ ((unused)) static const  char* temp_act_endpoint = "/temp_act";
__attribute__ ((unused)) static const  char* fan_act_endpoint  = "/fan_act";
__attribute__ ((unused)) static const  char* fan_get_endpoint  = "/fan_get";
#endif

// Status OLED (SSD1306 128x32 on the CAN-HAT I2C bus), the LED panel display node, and a CAN
// master that forwards both to a display node ("node", DeviceRouter::handleDisplayAct)
#if defined(DISPLAY_CONTROLLER) || defined(LEDPANEL_CONTROLLER) || defined(CAN_CONTROLLER_CANOPEN)
__attribute__ ((unused)) static const  char* display_act_endpoint = "/display_act";
__attribute__ ((unused)) static const  char* display_get_endpoint = "/display_get";
#endif

// Routing table inspection/override (CANopen builds)
__attribute__ ((unused)) static const  char* route_get_endpoint = "/route_get";
__attribute__ ((unused)) static const  char* route_set_endpoint = "/route_set";


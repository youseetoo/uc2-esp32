#pragma once
#include "Arduino.h"
#include "PinConfigDefault.h"
#undef PSXCONTROLLER

#define ESP32S3_MODEL_XIAO

// GPIO board (can-gpio-esp, XIAO ESP32-S3) with a NeoPixel strip on GPIO 1: a second LED
// board on the bus, next to the lamp ring (node 30). First use: the light strip around the
// stage for the overview camera.
//
// It does everything UC2_canopen_slave_gpio does, except that GPIO 1 drives the strip
// instead of output 1. The master sends LED commands here when they name the node:
//   {"task":"/ledarr_act","node":31,"led":{"action":"fill","r":255,"g":255,"b":255}}
#define LED_CONTROLLER             // NeoPixel strip on LED_PIN (OD 0x2200...0x2212)
#define DIGITAL_IN_CONTROLLER
#define DIGITAL_OUT_CONTROLLER
#define MESSAGE_CONTROLLER
#define CAN_BUS_ENABLED
#define CAN_RECEIVE_LED
#define CAN_CONTROLLER_CANOPEN
#define GPIO_CAN_SLAVE_CONTROLLER  // output 2, input 1 and collision sensor over CAN
#define I2C_BRIDGE_CONTROLLER      // generic raw-I2C passthrough (0x2350-0x2354)

struct UC2_canopen_slave_gpio_led : PinConfig
{
    /*
     XIAO ESP32S3 pins on the can-gpio-esp board:

       D0  GPIO_NUM_1   – NeoPixel data          (J101: 1 = data, 2 = GND, 3 = +5 V)
       D1  GPIO_NUM_2   – CAN RX
       D2  GPIO_NUM_3   – CAN TX
       D3  GPIO_NUM_4   – remote output 2        (J102: 1 = GPIO 4, 2 = GND, 3 = +5 V)
       D4  GPIO_NUM_5   – I2C SDA
       D5  GPIO_NUM_6   – I2C SCL
       D8  GPIO_NUM_7   – digital input 1
       D10 GPIO_NUM_9   – collision sensor ADC   (ADC1_CH8)
    */

    const char *pindefName = "UC2_canopen_slave_gpio_led";
    const unsigned long BAUDRATE = 115200;

    // ── CAN bus ──────────────────────────────────────────────────────────
    // Node 31, so that the board can sit on the bus next to a lamp ring (30) and a GPIO
    // board with the collision sensor (60). One board can do both jobs: give it node id 60
    // ({"task":"/can_act","nodeId":60} over its USB port) and name node 60 in LED commands.
    // The master listens to collision events from node 60 only.
    int8_t CAN_TX = GPIO_NUM_3; // D2
    int8_t CAN_RX = GPIO_NUM_2; // D1
    uint32_t CAN_ID_CURRENT = CAN_ID_LED_1; // default node-id 31

    // ── NeoPixel strip ───────────────────────────────────────────────────
    // WS2812B, 60 LEDs per metre, 41 LEDs = 683 mm, driven as a matrix of one row.
    int8_t LED_PIN = GPIO_NUM_1; // D0
    const uint8_t  MATRIX_W  = 41;
    const uint8_t  MATRIX_H  = 1;
    const uint16_t LED_COUNT = 41;

    // 41 LEDs at full white take 2.5 A, but one plug contact of J101 carries only about 1 A.
    // 89/255 keeps the strip below 0.9 A whatever the host sends: 255 in a command is the
    // brightest white the plug can feed. With +5 V at both ends of the strip (J101 and J102)
    // 178 is possible.
    uint8_t LED_MAX_BRIGHTNESS = 255;

    // ── Digital outputs and input ────────────────────────────────────────
    int8_t DIGITAL_OUT_1 = disabled;   // GPIO 1 drives the strip
    int8_t DIGITAL_OUT_2 = GPIO_NUM_4; // D3 -> remote-GPIO4
    int8_t DIGITAL_OUT_3 = disabled;

    int8_t DIGITAL_IN_1 = GPIO_NUM_7; // D8
    int8_t DIGITAL_IN_2 = disabled;
    int8_t DIGITAL_IN_3 = disabled;

    int8_t GPIO_ESTOP_PIN = disabled;

    // ── Collision sensor (see UC2_canopen_slave_gpio) ────────────────────
    int8_t   GPIO_COLLISION_ADC                 = GPIO_NUM_9; // D10
    uint16_t GPIO_COLLISION_THRESHOLD_DEFAULT   = 150;        // deviation band, ADC counts
    uint8_t  GPIO_COLLISION_SENSITIVITY_DEFAULT = 4;          // consecutive samples
    uint16_t GPIO_ADC_FILTER_ALPHA_X1024        = 128;        // EWMA alpha * 1024
    int8_t analogin_PIN_0 = GPIO_NUM_9;

    // ── Routing — the strip is LOCAL, everything else is OFF ─────────────
    int8_t ROUTE_LED       = 0;
    int8_t ROUTE_MOTOR[4]  = {2, 2, 2, 2};
    int8_t ROUTE_HOME[4]   = {2, 2, 2, 2};
    int8_t ROUTE_TMC[4]    = {2, 2, 2, 2};
    int8_t ROUTE_LASER[4]  = {2, 2, 2, 2};
    int8_t ROUTE_LASER_4   = 2;
    int8_t ROUTE_GALVO     = 2;

    // ── I2C — generic sensor passthrough bus (I2cBridge) ─────────────────
    int8_t I2C_SDA = GPIO_NUM_5; // D4
    int8_t I2C_SCL = GPIO_NUM_6; // D5
};

const UC2_canopen_slave_gpio_led pinConfig;

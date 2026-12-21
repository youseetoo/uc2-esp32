#pragma once
#include "Arduino.h"
#include "PinConfigDefault.h"
#undef PSXCONTROLLER

// Modules come from the env's build flags (platformio.ini: LEDPANEL_CONTROLLER, CANopen slave).

struct UC2_canopen_slave_ledpanel : PinConfig
{
    /*
     LED panel display node (FRAME-6212 LED matrix sidecar)
     ───────────────────────────────────────────────────────
     Adafruit Matrix Portal S3 (ESP32-S3, 8 MB flash) with a HUB75 RGB panel (Waveshare
     RGB-Matrix-P3-64x32, 1/16 scan) on its HUB75 socket. CAN through a 3.3 V transceiver
     (e.g. SN65HVD230) on the header: A3 = GPIO10 RX, A4 = GPIO11 TX. The panel and the board
     get 5 V from a buck on the bus's 12 V; at full white the panel draws about 4 A.

     HUB75 pins as wired on the Matrix Portal S3 (Adafruit's Protomatter examples):
       R1 42  G1 41  B1 40  R2 38  G2 39  B2 37   A 45  B 36  C 48  D 35  E 21
       CLK 2  LAT 47  OE 14
     Other board pins: NeoPixel 4, LED 13, buttons UP 6 / DOWN 7, light sensor A5 = GPIO5,
     STEMMA QT SDA 16 / SCL 17 (also the LIS3DH accelerometer).

     Commands: /display_act and /display_get on USB, or through the master with "node":32
     (OD 0x2A00 / 0x2A01). DOCS/LED_PANEL_DISPLAY.md.
    */

    const char *pindefName = "UC2_canopen_slave_ledpanel";
    const unsigned long BAUDRATE = 115200;
    bool DEBUG_CAN_ISO_TP = 0;

    // ── HUB75 panel ───────────────────────────────────────────────────────
    int8_t LEDPANEL_RGB[6] = {42, 41, 40, 38, 39, 37};
    int8_t LEDPANEL_ADDR[5] = {45, 36, 48, 35, 21};
    uint8_t LEDPANEL_ADDR_COUNT = 4; // 32 rows
    int8_t LEDPANEL_CLK = 2;
    int8_t LEDPANEL_LAT = 47;
    int8_t LEDPANEL_OE = 14;
    uint8_t LEDPANEL_BIT_DEPTH = 5;
    // Panel current at full white and brightness 255 (P3 64x32: about 4 A at 5 V) and the limit
    // every frame is held to. Set the limit to what the 5 V buck gives, minus the board (~0.2 A).
    uint32_t LEDPANEL_FULL_WHITE_MA = 4000;
    uint32_t LEDPANEL_MAX_MA = 3000;

    // ── CAN bus ───────────────────────────────────────────────────────────
    // With the CAN GPIO board as transceiver (no XIAO, D0-D1 and D2-D3 bridged): A4 -> D2/D3
    // (transceiver TXD), A3 -> D1/D0 (transceiver RXD).
    int8_t CAN_TX = GPIO_NUM_11; // A4
    int8_t CAN_RX = GPIO_NUM_10; // A3
    uint32_t CAN_ID_CURRENT = CAN_ID_DISPLAY_0; // 32

    // Nothing else on this board is driven: no routes, no I2C.
    int8_t ROUTE_LED = 2;
    int8_t ROUTE_LASER[4] = {2, 2, 2, 2};
    int8_t I2C_SCL = -1;
    int8_t I2C_SDA = -1;
};

const UC2_canopen_slave_ledpanel pinConfig;

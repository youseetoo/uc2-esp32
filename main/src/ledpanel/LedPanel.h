#pragma once
#include <PinConfig.h>
#include "cJSON.h"
#include "PanelLogic.h"
#include <stddef.h>
#include <stdint.h>

// LedPanel
// ---------------------------------------------------------------------------
// A HUB75 RGB LED panel (64 x 32) on an Adafruit Matrix Portal S3, as a CANopen slave (node 32):
// the FRAME's LED matrix sidecar. Shows an advert (logo, website, running text, cube and
// microscope animations), the running experiment / job / lab-automation step, or a workflow.
//
// Commands: the status OLED's /display_act and /display_get with more keys; on the node's USB
// port directly, through the CAN master with "node":32 (OD 0x2A00 carries the display object as
// JSON text, 0x2A01 the state word). Protocol: DOCS/LED_PANEL_DISPLAY.md.
//
// Brightness defaults to 255; each frame is drawn with a gain that keeps the estimated panel
// current at or below pinConfig.LEDPANEL_MAX_MA (PanelLogic::drive).
namespace LedPanel
{
    static constexpr size_t JSON_MAX = PanelLogic::JSON_MAX;

    void setup();
    void loop();

    int act(cJSON *root);    // {"task":"/display_act","display":{...}}
    cJSON *get(cJSON *root); // {"task":"/display_get"}

    // A complete display object as JSON text (OD 0x2A00, from the CANopen task): copied into a
    // queue and applied in loop(). False when the text is too long or the queue is full.
    bool enqueueJson(const char *txt, size_t len);

    // State word of OD 0x2A01 (PanelLogic::packState).
    uint32_t stateWord();
}

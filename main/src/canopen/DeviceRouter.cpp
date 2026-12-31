// DeviceRouter.cpp — Routing-table-driven command dispatcher.
// Consults RoutingTable to decide LOCAL vs REMOTE for each logical device.
// Active on ALL builds. REMOTE dispatch requires CAN_CONTROLLER_CANOPEN.
#include "DeviceRouter.h"
#include <PinConfig.h>

#include "../config/RuntimeConfig.h"
#include "RoutingTable.h"
#include "../serial/Endpoints.h"
#include "esp_log.h"
#include <cstring>
#include <algorithm>

#ifdef CAN_CONTROLLER_CANOPEN
#include "CANopenModule.h"
#include "UC2_OD_Indices.h"
#include "../ledpanel/PanelLogic.h"
#ifndef CANOPEN_OTA_NO_SENDER
#include "OtaBinaryReceive.h"
#endif
#endif
#ifdef MOTOR_CONTROLLER
#include "../motor/Motion.h"
#endif
#ifdef LASER_CONTROLLER
#include "../laser/LaserController.h"
#include "../laser/StrobeRoute.h"
#endif
#ifdef LED_CONTROLLER
#include "../led/LedController.h"
#endif
#ifdef GALVO_CONTROLLER
#include "../scanner/GalvoController.h"
#endif
#ifdef TMC_CONTROLLER
#include "../tmc/TMCController.h"
#endif
#ifdef DIGITAL_OUT_CONTROLLER
#include "../digitalout/DigitalOutController.h"
#endif
#ifdef DIGITAL_IN_CONTROLLER
#include "../digitalin/DigitalInController.h"
#endif
#ifdef GPIO_CAN_SLAVE_CONTROLLER
#include "../gpio_can/GpioCanSlave.h"
#endif
#ifdef I2C_BRIDGE_CONTROLLER
#include "../i2c/I2cBridge.h"
#endif
#ifdef PTZ_KEYBOARD_CONTROLLER
#include "../ptz/PtzKeyboard.h"
#endif
#ifdef JOYSTICK_USBHOST_PROVIDER
#include "../joystick/JoystickRouter.h"
#endif
#include "cJsonTool.h"
#include "../serial/Reply.h"

#include "../state/State.h"


static const char* TAG = "UC2_DR";

static uint8_t extractRemoteNode(cJSON* doc);

#ifdef CAN_CONTROLLER_CANOPEN
// A command for a node: it took the values, or it did not answer.
static cJSON* sentTo(uint8_t node, bool ok) {
    return ok ? Reply::ok() : Reply::refuse(Reply::UNREACHABLE, "node %u did not answer", node);
}
#endif

// ============================================================================
// Route a task to the correct handler via the routing table
// ============================================================================
cJSON* DeviceRouter::routeCommand(const char* task, cJSON* doc) {
    if (task == nullptr || doc == nullptr) return nullptr;
    log_i("DeviceRouter received task: %s", task);
#ifdef MOTOR_CONTROLLER
    if (strcmp(task, motor_act_endpoint) == 0)
        return Motion::act(doc);
    if (strcmp(task, motor_get_endpoint) == 0)
        return Motion::get();
#endif
#ifdef LASER_CONTROLLER
    if (strcmp(task, laser_act_endpoint) == 0)
        return handleLaserAct(doc);
    if (strcmp(task, laser_get_endpoint) == 0)
        return handleLaserGet(doc);
#endif
#ifdef HOME_MOTOR
    if (strcmp(task, home_act_endpoint) == 0)
        return Motion::home(doc);
#endif
#ifdef LED_CONTROLLER
    if (strcmp(task, ledarr_act_endpoint) == 0)
        return handleLedAct(doc);
    if (strcmp(task, ledarr_get_endpoint) == 0)
        return handleLedGet(doc);
#endif
#ifdef GALVO_CONTROLLER
    if (strcmp(task, galvo_act_endpoint) == 0)
        return handleGalvoAct(doc);
    if (strcmp(task, galvo_get_endpoint) == 0)
        return handleGalvoGet(doc);
#endif
#ifdef TMC_CONTROLLER
    if (strcmp(task, tmc_act_endpoint) == 0)
        return handleTmcAct(doc);
    if (strcmp(task, tmc_get_endpoint) == 0)
        return handleTmcGet(doc);
#endif

    // Digital I/O — always routed, even on builds without local DIGITAL_*_CONTROLLER.
    // A master without a local DigitalOutController still needs to forward
    // /digitalout_act to a remote GPIO slave; that's the primary use case.
    if (strcmp(task, digitalout_act_endpoint) == 0)
        return handleDigitalOutAct(doc);
    if (strcmp(task, digitalout_get_endpoint) == 0)
        return handleDigitalOutGet(doc);
    if (strcmp(task, digitalin_get_endpoint) == 0)
        return handleDigitalInGet(doc);

    // GPIO-slave collision detector (local on GPIO slave, SDO on master)
    if (strcmp(task, gpio_act_endpoint) == 0)
        return handleGpioAct(doc);
    if (strcmp(task, gpio_get_endpoint) == 0)
        return handleGpioGet(doc);

    // Generic I2C passthrough on the GPIO slave (local on slave, SDO on master)
    if (strcmp(task, i2c_act_endpoint) == 0)
        return handleI2cAct(doc);
    if (strcmp(task, i2c_get_endpoint) == 0)
        return handleI2cGet(doc);

#ifdef CAN_CONTROLLER_CANOPEN
    // LED panel display node: forwarded only when the command names a node
    if (strcmp(task, display_act_endpoint) == 0)
        return handleDisplayAct(doc);
    if (strcmp(task, display_get_endpoint) == 0)
        return handleDisplayGet(doc);
#endif

#ifdef PTZ_KEYBOARD_CONTROLLER
    // PTZ keyboard bridge — debug/config, local only (USB serial on the node)
    if (strcmp(task, ptz_act_endpoint) == 0)
        return PtzKeyboard::act(doc);
    if (strcmp(task, ptz_get_endpoint) == 0)
        return PtzKeyboard::get(doc);
#endif

#ifdef JOYSTICK_USBHOST_PROVIDER
    // DS4 joystick bridge — speed-scaling config, local only (USB serial on the node)
    if (strcmp(task, joystick_act_endpoint) == 0)
        return JoystickRouter::act(doc);
    if (strcmp(task, joystick_get_endpoint) == 0)
        return JoystickRouter::get(doc);
#endif

    // State act — handles "restart" with optional remote nodeId targeting.
    // state_get stays in SerialProcess for now (local State::get also serves
    // the master uptime; remote uptime is reachable via /can_get).
    if (strcmp(task, state_act_endpoint) == 0) // {"task":"/state_act","state":"restart","nodeId":11}
        return handleStateAct(doc);

#if defined(CAN_CONTROLLER_CANOPEN) && !defined(CANOPEN_OTA_NO_SENDER)
    if (strcmp(task, ota_start_endpoint) == 0){
        return handleOtaStart(doc);
    }
#endif

    return nullptr; // not a routed command
}

// ============================================================================
// Laser act — routing-table dispatch
// REMOTE: the reply says whether the node confirmed the value. Without the
// confirmation the light may still have changed: the node takes a value before
// it answers.
// ============================================================================
cJSON* DeviceRouter::handleLaserAct(cJSON* doc) {
#ifdef LASER_CONTROLLER
    cJSON* idItem = cJSON_GetObjectItem(doc, "LASERid");
    if (!cJSON_IsNumber(idItem)) return Reply::refuse(Reply::BAD_REQUEST, "no \"LASERid\"");
    const int laserid = idItem->valueint;

    // Strobed sweep: {"task":"/laser_act","LASERid":4,"strobe":{"enable":1,"delayUs":1200,"widthUs":20}}
    // Routed like any laser command (LOCAL LaserStrobe / REMOTE SDO to the node).
    // On a board with an overdrive FET (LASER_0_STROBE) the node flashes the FET.
    cJSON* strobeItem = cJSON_GetObjectItem(doc, "strobe");
    if (cJSON_IsObject(strobeItem)) {
        cJSON* en = cJSON_GetObjectItem(strobeItem, "enable");
        const bool enable = !en || (cJSON_IsNumber(en) ? en->valueint != 0 : cJSON_IsTrue(en));
        const int delayUs = std::max(0, cJsonTool::getJsonInt(strobeItem, "delayUs"));
        const int widthUs = cJsonTool::getJsonInt(strobeItem, "widthUs", 0);
        // Bench test: {"task":"/laser_act","LASERid":0,"strobe":{"test":10,"widthUs":10,"periodMs":100}}
        // n flashes, then the strobe is off again; node-side width/duty limits apply.
        const int flashes = cJsonTool::getJsonInt(strobeItem, "test", 0);
        StrobeRoute::Result r = flashes > 0
            ? StrobeRoute::test(laserid, (uint32_t)flashes, widthUs > 0 ? (uint32_t)widthUs : 10u,
                                (uint32_t)std::max(0, cJsonTool::getJsonInt(strobeItem, "periodMs", 100)))
            : StrobeRoute::configure(laserid, enable, (uint32_t)delayUs, widthUs > 0 ? (uint32_t)widthUs : 20u);
        cJSON* resp = r.ok ? Reply::ok() : Reply::refuse(r.silent ? Reply::UNREACHABLE : Reply::BAD_REQUEST,
                                                          "%s", r.error ? r.error : "strobe refused");
        cJSON_AddItemToObject(resp, "strobe", StrobeRoute::toJson(r));
        return resp;
    }

    const auto* route = UC2::RoutingTable::find(UC2::RouteEntry::LASER, (uint8_t)laserid);
    if (!route || route->where == UC2::RouteEntry::OFF)
        return Reply::refuse(Reply::BAD_REQUEST, "no laser %d", laserid);
    if (route->where == UC2::RouteEntry::LOCAL)
        return LaserController::act(doc); // PWM frequency/resolution, despeckle and servo too

#ifdef CAN_CONTROLLER_CANOPEN
    cJSON* valItem = cJSON_GetObjectItem(doc, "LASERval");
    if (!cJSON_IsNumber(valItem)) return Reply::refuse(Reply::BAD_REQUEST, "no \"LASERval\"");
    const uint16_t pwm = (uint16_t)std::min(std::max(valItem->valueint, 0), 65535);
    return sentTo(route->nodeId, CANopenModule::writeSDO_u16(route->nodeId, UC2_OD::LASER_PWM_VALUE,
                                                             route->subAxis + 1, pwm));
#else
    return Reply::refuse(Reply::BAD_REQUEST, "laser %d is on another board, and this one has no CAN bus", laserid);
#endif
#else
    return nullptr;
#endif
}

// ============================================================================
// LED act — routing-table dispatch.
// More than one LED board can sit on the bus. "node" names the one that is meant;
// without it the command goes where ROUTE_LED points (the lamp):
//   {"task":"/ledarr_act","led":{"action":"fill","r":80,"g":80,"b":80}}
//   {"task":"/ledarr_act","node":31,"led":{"action":"fill","r":80,"g":80,"b":80}}
// ============================================================================
cJSON* DeviceRouter::handleLedAct(cJSON* doc) {
#ifdef LED_CONTROLLER
    log_i("Handling led_act via DeviceRouter");
    const auto* route = UC2::RoutingTable::find(UC2::RouteEntry::LED, 0);

    // A named node goes past the routing table, on the master only. Any other board
    // runs the command itself.
    const uint8_t namedNode     = extractRemoteNode(doc);
    const bool    forwardToNode = namedNode > 0 && runtimeConfig.isMaster();

    if (!forwardToNode && (!route || route->where == UC2::RouteEntry::OFF))
        return Reply::refuse(Reply::BAD_REQUEST, "no LED array");

    if (!forwardToNode && route->where == UC2::RouteEntry::LOCAL)
        return LedController::act(doc);
    else { // REMOTE
#ifdef CAN_CONTROLLER_CANOPEN
        const uint8_t nodeId = forwardToNode ? namedNode : route->nodeId;
        log_i("Routing led_act to REMOTE node 0x%02X", nodeId);
        cJSON* led = cJSON_GetObjectItem(doc, "led");
        if (!led) return Reply::refuse(Reply::BAD_REQUEST, "no \"led\"");

        if (pinConfig.HYBRID_LED_DUAL_OUTPUT && !forwardToNode){
            // also apply the settings to the led locally
            cJSON_Delete(LedController::act(doc));
        }

        bool ok = true;

        // Derive LED array mode from the high-level "action" field so the slave
        // can reconstruct the intended pattern.  The slave's setMode() maps:
        //   0 = OFF
        //   1 = FILL (uniform colour for the whole strip)
        //   2 = HALVES left    3 = HALVES right
        //   4 = HALVES top     5 = HALVES bottom
        // Falls back to any explicit "LEDArrMode" value if present.
        //
        // NOTE: actions like "single" (ledIndex+RGB) and pattern actions
        // ("circles", "rings") are NOT representable by the current SDO OD
        // (LED_ARRAY_MODE + LED_UNIFORM_COLOUR).  Until a dedicated OD entry
        // for per-index pixel writes is added on the slave, route them via
        // the per-pixel LED_PIXEL_DATA path if the caller supplied a
        // "led_array"; otherwise refuse so we don't silently light the whole
        // strip.
        uint8_t ledMode = 1; // default: on (fill)
        bool actionUnsupported = false;
        cJSON* jAction = cJSON_GetObjectItem(led, "action");
        if (jAction && cJSON_IsString(jAction)) {
            const char* actStr = jAction->valuestring;
            if (strcasecmp(actStr, "off") == 0) {
                ledMode = 0;
            } else if (strcasecmp(actStr, "halves") == 0) {
                cJSON* jRegion = cJSON_GetObjectItem(led, "region");
                const char* region = (jRegion && cJSON_IsString(jRegion)) ? jRegion->valuestring : "left";
                if      (strcasecmp(region, "right")  == 0) ledMode = 3;
                else if (strcasecmp(region, "top")    == 0) ledMode = 4;
                else if (strcasecmp(region, "bottom") == 0) ledMode = 5;
                else                                         ledMode = 2; // default: left
            } else if (strcasecmp(actStr, "single")  == 0 ||
                       strcasecmp(actStr, "circles") == 0 ||
                       strcasecmp(actStr, "rings")   == 0 ||
                       strcasecmp(actStr, "status")  == 0) {
                actionUnsupported = true;
            }
            // fill / uniform → mode 1
        }
        // Allow explicit "LEDArrMode" override
        cJSON* jLedArrMode = cJSON_GetObjectItem(led, "LEDArrMode");
        if (jLedArrMode && cJSON_IsNumber(jLedArrMode)) ledMode = (uint8_t)jLedArrMode->valueint;

        // Single pixels go out as "custom": the LEDArrMode that host libraries send along
        // (0 = array in their own numbering) would switch the strip off first.
        cJSON* jArrEarly = cJSON_GetObjectItem(led, "led_array");
        const bool hasPixels = jArrEarly && cJSON_IsArray(jArrEarly);
        if (hasPixels) ledMode = LedController::LED_MODE_CUSTOM;

        // Refuse actions we can't represent via the current OD, unless the
        // caller supplied an explicit per-pixel led_array (handled below).
        // LEDArrMode does not count here: hosts send 2 with "single" (their own
        // numbering again), which is the left half in the OD.
        if (actionUnsupported && !hasPixels) {
            // "single" → write 5 bytes to LED_SINGLE_PIXEL (0x2211).
            if (jAction && strcasecmp(jAction->valuestring, "single") == 0) {
                cJSON* jIdx = cJSON_GetObjectItem(led, "ledIndex");
                if (!cJSON_IsNumber(jIdx)) return Reply::refuse(Reply::BAD_REQUEST, "\"single\" needs \"ledIndex\"");
                uint16_t idx = (uint16_t)jIdx->valueint;
                cJSON* sjr = cJSON_GetObjectItem(led, "r");
                cJSON* sjg = cJSON_GetObjectItem(led, "g");
                cJSON* sjb = cJSON_GetObjectItem(led, "b");
                uint8_t rr = (sjr && cJSON_IsNumber(sjr)) ? (uint8_t)sjr->valueint : 0;
                uint8_t gg = (sjg && cJSON_IsNumber(sjg)) ? (uint8_t)sjg->valueint : 0;
                uint8_t bb = (sjb && cJSON_IsNumber(sjb)) ? (uint8_t)sjb->valueint : 0;
                uint8_t payload[5] = {
                    (uint8_t)(idx & 0xFF), (uint8_t)((idx >> 8) & 0xFF),
                    rr, gg, bb
                };
                log_i("Routing LED single pixel: idx=%u R:%u G:%u B:%u", idx, rr, gg, bb);
                return sentTo(nodeId, CANopenModule::writeSDO(nodeId, UC2_OD::LED_SINGLE_PIXEL, 0,
                                                              payload, sizeof(payload)));
            }
            // "circles" / "rings" → write 5 bytes to LED_SHAPE (0x2212).
            if (jAction && (strcasecmp(jAction->valuestring, "rings")   == 0 ||
                            strcasecmp(jAction->valuestring, "circles") == 0)) {
                uint8_t shape = (strcasecmp(jAction->valuestring, "circles") == 0) ? 1 : 0;
                cJSON* jRad = cJSON_GetObjectItem(led, "radius");
                uint8_t radius = (jRad && cJSON_IsNumber(jRad)) ? (uint8_t)jRad->valueint : 1;
                cJSON* sjr2 = cJSON_GetObjectItem(led, "r");
                cJSON* sjg2 = cJSON_GetObjectItem(led, "g");
                cJSON* sjb2 = cJSON_GetObjectItem(led, "b");
                uint8_t rr = (sjr2 && cJSON_IsNumber(sjr2)) ? (uint8_t)sjr2->valueint : 0;
                uint8_t gg = (sjg2 && cJSON_IsNumber(sjg2)) ? (uint8_t)sjg2->valueint : 0;
                uint8_t bb = (sjb2 && cJSON_IsNumber(sjb2)) ? (uint8_t)sjb2->valueint : 0;
                uint8_t payload[5] = { shape, radius, rr, gg, bb };
                log_i("Routing LED shape: %s radius=%u R:%u G:%u B:%u",
                      jAction->valuestring, radius, rr, gg, bb);
                return sentTo(nodeId, CANopenModule::writeSDO(nodeId, UC2_OD::LED_SHAPE, 0,
                                                              payload, sizeof(payload)));
            }
            // Any remaining unsupported action — refuse. That includes "status": as a
            // fill it would switch the light on in its last colour.
            return Reply::refuse(Reply::BAD_REQUEST, "\"%s\" does not work on an LED board of the CAN bus; send \"led_array\"",
                                 jAction->valuestring);
        }

        log_i("Setting LED array mode to %u", ledMode);
        ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::LED_ARRAY_MODE, 0, ledMode);

        // Brightness — skip subsequent SDO writes once a write has failed,
        // so an unhealthy bus doesn't cost 250 ms per remaining field.
        cJSON* br = cJSON_GetObjectItem(led, "brightness");
        if (ok && br && cJSON_IsNumber(br)) {
            uint8_t b = (uint8_t)br->valueint;
            log_i("Setting LED brightness to %u", b);
            ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::LED_BRIGHTNESS, 0, b);
        }

        // Uniform colour (r, g, b packed into u32)
        cJSON* jr = cJSON_GetObjectItem(led, "r");
        cJSON* jg = cJSON_GetObjectItem(led, "g");
        cJSON* jb = cJSON_GetObjectItem(led, "b");
        if (ok && (jr || jg || jb)) {
            uint8_t rr = (jr && cJSON_IsNumber(jr)) ? (uint8_t)jr->valueint : 0;
            uint8_t gg = (jg && cJSON_IsNumber(jg)) ? (uint8_t)jg->valueint : 0;
            uint8_t bb = (jb && cJSON_IsNumber(jb)) ? (uint8_t)jb->valueint : 0;
            uint32_t colour = ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | bb;
            log_i("Setting LED uniform colour to R:%u G:%u B:%u (0x%06X)", rr, gg, bb, colour);
            ok = CANopenModule::writeSDO_u32(nodeId, UC2_OD::LED_UNIFORM_COLOUR, 0, colour);
        }

        // Pattern
        cJSON* pat = cJSON_GetObjectItem(led, "patternId");
        if (ok && pat && cJSON_IsNumber(pat)) {
            uint8_t p = (uint8_t)pat->valueint;
            log_i("Setting LED pattern ID to %u", p);
            ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::LED_PATTERN_ID, 0, p);
        }
        cJSON* patSpeed = cJSON_GetObjectItem(led, "patternSpeed");
        if (ok && patSpeed && cJSON_IsNumber(patSpeed)) {
            uint16_t s = (uint16_t)patSpeed->valueint;
            log_i("Setting LED pattern speed to %u", s);
            ok = CANopenModule::writeSDO_u16(nodeId, UC2_OD::LED_PATTERN_SPEED, 0, s);
        }

        // Per-pixel array — SDO domain (segmented) transfer
        cJSON* arr = cJSON_GetObjectItem(led, "led_array");
        if (ok && arr && cJSON_IsArray(arr)) {
            int n = cJSON_GetArraySize(arr);
            if (n > 0) {
                uint8_t* buf = (uint8_t*)malloc(n * 3);
                if (buf) {
                    for (int i = 0; i < n; i++) {
                        cJSON* px = cJSON_GetArrayItem(arr, i);
                        cJSON* pr = cJSON_GetObjectItem(px, "r");
                        cJSON* pg = cJSON_GetObjectItem(px, "g");
                        cJSON* pb = cJSON_GetObjectItem(px, "b");
                        buf[i*3+0] = (pr && cJSON_IsNumber(pr)) ? (uint8_t)pr->valueint : 0;
                        buf[i*3+1] = (pg && cJSON_IsNumber(pg)) ? (uint8_t)pg->valueint : 0;
                        buf[i*3+2] = (pb && cJSON_IsNumber(pb)) ? (uint8_t)pb->valueint : 0;
                    }
                    ok = CANopenModule::writeSDODomain(nodeId, UC2_OD::LED_PIXEL_DATA, 0, buf, n * 3);
                    free(buf);
                } else {
                    return Reply::refuse(Reply::BUSY, "no memory for %d pixels", n);
                }
            }
        }

        return sentTo(nodeId, ok);
#else
        return Reply::refuse(Reply::BAD_REQUEST, "the LED array is on another board, and this one has no CAN bus");
#endif
    }
#else
    return nullptr;
#endif
}

// ============================================================================
// Galvo act — routing-table dispatch
// ============================================================================
cJSON* DeviceRouter::handleGalvoAct(cJSON* doc) {
#ifdef GALVO_CONTROLLER
    const auto* route = UC2::RoutingTable::find(UC2::RouteEntry::GALVO, 0);

    if (!route || route->where == UC2::RouteEntry::OFF)
        return Reply::refuse(Reply::BAD_REQUEST, "no galvo");

    if (route->where == UC2::RouteEntry::LOCAL) {
        log_i("Routing galvo_act to LOCAL galvo controller");
        return GalvoController::act(doc);
    } else { // REMOTE
#ifdef CAN_CONTROLLER_CANOPEN
        log_i("Routing galvo_act to REMOTE node 0x%02X", route->nodeId);
        uint8_t nodeId = route->nodeId;
        bool ok = true;

        // Check for stop command
        cJSON* stop_cmd = cJSON_GetObjectItem(doc, "stop");
        if (stop_cmd && cJSON_IsTrue(stop_cmd)) {
            log_i("Issuing galvo stop command to node 0x%02X", nodeId);
            return sentTo(nodeId, CANopenModule::writeSDO_u8(nodeId, UC2_OD::GALVO_COMMAND_WORD, 0,
                                                             (uint8_t)GALVO_CMD_STOP));
        }

        // Circle (ring TIRF) — the 13 parameters into GALVO_CIRCLE (0x2611, centre
        // and radii in 16-bit units, see GalvoCircleSub), then the CIRCLE doorbell.
        // The slave re-checks the circle against its DAC range and logs a reject.
        cJSON* circle_obj = cJSON_GetObjectItem(doc, "circle");
        if (circle_obj) {
            cJSON* bitsItem = cJSON_GetObjectItem(doc, "bits");
            const int bits = (bitsItem && cJSON_IsNumber(bitsItem)) ? bitsItem->valueint
                                                                     : GalvoCodes::API_BITS;
            CircleConfig circle;
            const char* why = nullptr;
            if (!GalvoController::parseCircleJson(circle_obj, bits, circle, &why))
                return Reply::refuse(Reply::BAD_REQUEST, "%s", why ? why : "invalid circle");
            int32_t subs[GalvoCircleSub::COUNT];
            GalvoController::circleToCan(circle, bits, subs);
            for (uint8_t s = 1; s <= GalvoCircleSub::COUNT; ++s)
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_CIRCLE, s, subs[s - 1]) && ok;
            ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::GALVO_COMMAND_WORD, 0,
                                            (uint8_t)GALVO_CMD_CIRCLE) && ok;
            log_i("Galvo circle sent to node 0x%02X: r (%u, %u), %u points, %lu us/turn",
                  nodeId, circle.rx, circle.ry, circle.points, (unsigned long)circle.period_us);
            cJSON* resp = sentTo(nodeId, ok);
            cJSON_AddItemToObject(resp, "circle", GalvoController::circleToJson(circle, bits, bits));
            return resp;
        }

        // Arbitrary point list — pack {header + points} and stream to the slave
        // via an SDO domain (segmented) write to GALVO_POINTS_DATA (0x2610). The
        // slave's OD extension reassembles it and starts an arbitrary-point scan.
        cJSON* points_arr = cJSON_GetObjectItem(doc, "points");
        if (points_arr && cJSON_IsArray(points_arr)) {
            int n = cJSON_GetArraySize(points_arr);
            if (n <= 0 || n > SCANNER_MAX_ARBITRARY_POINTS)
                return Reply::refuse(Reply::BAD_REQUEST, "%d points, 1 to %d are possible", n, SCANNER_MAX_ARBITRARY_POINTS);

            // Optional laser_trigger string -> TriggerMode enum (default AUTO=0)
            uint8_t trigMode = 0;
            cJSON* lt = cJSON_GetObjectItem(doc, "laser_trigger");
            if (lt && cJSON_IsString(lt)) {
                const char* s = cJSON_GetStringValue(lt);
                if (strcmp(s, "HIGH") == 0) trigMode = 1;
                else if (strcmp(s, "LOW") == 0) trigMode = 2;
                else if (strcmp(s, "CONTINUOUS") == 0) trigMode = 3;
            }

            size_t bufLen = sizeof(GalvoPointsHeader) + (size_t)n * sizeof(ArbitraryScanPoint);
            uint8_t* buf = (uint8_t*)malloc(bufLen);
            if (!buf) return Reply::refuse(Reply::BUSY, "no memory for %d points", n);
            GalvoPointsHeader hdr;
            hdr.trigger_mode = trigMode;
            hdr.point_count = (uint16_t)n;
            memcpy(buf, &hdr, sizeof(hdr));

            uint8_t* p = buf + sizeof(hdr);
            bool valid = true;
            for (int i = 0; i < n; i++) {
                cJSON* pt = cJSON_GetArrayItem(points_arr, i);
                cJSON* xi = pt ? cJSON_GetObjectItem(pt, "x") : nullptr;
                cJSON* yi = pt ? cJSON_GetObjectItem(pt, "y") : nullptr;
                cJSON* di = pt ? cJSON_GetObjectItem(pt, "dwell_us") : nullptr;
                if (!xi || !yi || !di) { valid = false; break; }
                ArbitraryScanPoint sp;
                sp.x = (uint16_t)cJSON_GetNumberValue(xi);
                sp.y = (uint16_t)cJSON_GetNumberValue(yi);
                sp.dwell_us = (uint32_t)cJSON_GetNumberValue(di);
                if (sp.x > 4095 || sp.y > 4095) { valid = false; break; }
                memcpy(p, &sp, sizeof(sp));
                p += sizeof(sp);
            }
            if (!valid) {
                free(buf);
                return Reply::refuse(Reply::BAD_REQUEST, "a point without x, y or dwell_us, or outside 0 to 4095");
            }

            log_i("Sending %d galvo points to node 0x%02X (%u bytes, trig=%u)",
                  n, nodeId, (unsigned)bufLen, (unsigned)trigMode);
            ok = CANopenModule::writeSDODomain(nodeId, UC2_OD::GALVO_POINTS_DATA, 0, buf, bufLen);
            free(buf);
            cJSON* resp = sentTo(nodeId, ok);
            cJSON_AddNumberToObject(resp, "point_count", n);
            return resp;
        }

        // Check for config — push scan parameters via SDO then issue command
        cJSON* config_obj = cJSON_GetObjectItem(doc, "config");
        if (config_obj) {
            cJSON* item;
            // {"task":"/galvo_act", "config": {"nx":256,"ny":256,"x_min":500,"x_max":3500,"y_min":500,"y_max":3500,"pre_samples":0,"fly_samples":0,"sample_period_us":0,"frame_count":0,"bidirectional":false}}
            log_i("Configuring galvo scan parameters for node 0x%02X", nodeId);
            if ((item = cJSON_GetObjectItem(config_obj, "x_min")))
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_X_START, 0, item->valueint) && ok;
            if ((item = cJSON_GetObjectItem(config_obj, "y_min")))
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_Y_START, 0, item->valueint) && ok;
            if ((item = cJSON_GetObjectItem(config_obj, "nx")))
                ok = CANopenModule::writeSDO_u16(nodeId, UC2_OD::GALVO_N_STEPS_LINE, 0, (uint16_t)item->valueint) && ok;
            if ((item = cJSON_GetObjectItem(config_obj, "ny")))
                ok = CANopenModule::writeSDO_u16(nodeId, UC2_OD::GALVO_N_STEPS_PIXEL, 0, (uint16_t)item->valueint) && ok;
            if ((item = cJSON_GetObjectItem(config_obj, "sample_period_us")))
                ok = CANopenModule::writeSDO_u32(nodeId, UC2_OD::GALVO_SCAN_SPEED, 0, (uint32_t)item->valueint) && ok;
            if ((item = cJSON_GetObjectItem(config_obj, "pre_samples")))
                ok = CANopenModule::writeSDO_u16(nodeId, UC2_OD::GALVO_T_PRE_US, 0, (uint16_t)item->valueint) && ok;
            if ((item = cJSON_GetObjectItem(config_obj, "fly_samples")))
                ok = CANopenModule::writeSDO_u16(nodeId, UC2_OD::GALVO_T_POST_US, 0, (uint16_t)item->valueint) && ok;
            // enable_trigger and hw_pixel_clock share one object (see galvoPackTrigger).
            // Either one alone takes the ScanConfig default for the other.
            cJSON* trig = cJSON_GetObjectItem(config_obj, "enable_trigger");
            cJSON* hwClk = cJSON_GetObjectItem(config_obj, "hw_pixel_clock");
            if (trig || hwClk) {
                const ScanConfig def;
                uint8_t od = galvoPackTrigger(trig ? (uint8_t)trig->valueint : def.enable_trigger,
                                              hwClk ? hwClk->valueint != 0 : def.hw_pixel_clock != 0);
                ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::GALVO_CAMERA_TRIGGER_MODE, 0, od) && ok;
            }
            // bidirectional + line_settle_samples are consumed by the scanner core
            // but had no dedicated OD entry, so they never reached the slave. Reuse
            // the two otherwise-unused galvo slots as transport containers:
            //   GALVO_D_STEPS_LINE  (0x2607) -> bidirectional (0/1)
            //   GALVO_D_STEPS_PIXEL (0x2608) -> line_settle_samples
            // The slave decodes these back in syncRpdoToModules_slave (see there).
            {
                cJSON* bidir = cJSON_GetObjectItem(config_obj, "bidirectional");
                // Accept either a JSON bool (true/false) or a number (0/1).
                uint16_t bidirVal = (bidir && (cJSON_IsTrue(bidir) ||
                                     (cJSON_IsNumber(bidir) && bidir->valueint != 0))) ? 1 : 0;
                ok = CANopenModule::writeSDO_u16(nodeId, UC2_OD::GALVO_D_STEPS_LINE, 0, bidirVal) && ok;
            }
            if ((item = cJSON_GetObjectItem(config_obj, "line_settle_samples")))
                ok = CANopenModule::writeSDO_u16(nodeId, UC2_OD::GALVO_D_STEPS_PIXEL, 0, (uint16_t)item->valueint) && ok;

            // Window far edge: x_step/y_step = 0 tells the satellite to read
            // x_max/y_max from GALVO_TARGET_POSITION sub 1/2 (exact). An integer
            // step (max-min)/n shrank the window and was 0 for n > max-min.
            // A satellite older than this change rejects step 0 (no scan).
            cJSON* xMax = cJSON_GetObjectItem(config_obj, "x_max");
            cJSON* yMax = cJSON_GetObjectItem(config_obj, "y_max");
            if (xMax) {
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_TARGET_POSITION, 1, xMax->valueint) && ok;
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_X_STEP, 0, 0) && ok;
            }
            if (yMax) {
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_TARGET_POSITION, 2, yMax->valueint) && ok;
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_Y_STEP, 0, 0) && ok;
            }

            // Issue raster scan command
            ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::GALVO_COMMAND_WORD, 0, (uint8_t)GALVO_CMD_RASTER) && ok;
            return sentTo(nodeId, ok);
        }

        // Direct X/Y positioning
        cJSON* galvo = cJSON_GetObjectItem(doc, "galvo");
        if (galvo) {
            cJSON* tx = cJSON_GetObjectItem(galvo, "x");
            cJSON* ty = cJSON_GetObjectItem(galvo, "y");
            if (tx) {
                int32_t v = tx->valueint;
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_TARGET_POSITION, 1, v) && ok;
            }
            if (ty) {
                int32_t v = ty->valueint;
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_TARGET_POSITION, 2, v) && ok;
            }
            if (tx || ty) {
                // Issue goto command
                uint8_t cmd = GALVO_CMD_GOTO;
                ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::GALVO_COMMAND_WORD, 0, cmd) && ok;
            }
        }
        return sentTo(nodeId, ok);
#else
        return Reply::refuse(Reply::BAD_REQUEST, "the galvo is on another board, and this one has no CAN bus");
#endif
    }
#else
    return nullptr;
#endif
}

// ============================================================================
// TMC act — routing-table dispatch
// REMOTE: write the TMC OD entries (0x2020..0x2026) for the slave's axis,
// the slave's syncRpdoToModules_slave reassembles a TMCData and applies it.
// LOCAL : delegate to TMCController::act for the legacy single-board path.
// ============================================================================
cJSON* DeviceRouter::handleTmcAct(cJSON* doc) {
#ifdef TMC_CONTROLLER
    int axis = cJsonTool::getJsonInt(doc, "axis");
    if (axis < 0) axis = 0;

    const auto* route = UC2::RoutingTable::find(
        UC2::RouteEntry::TMC, (uint8_t)axis);

    // Default to local when no route is configured (single-board builds).
    bool isRemote = (route && route->where == UC2::RouteEntry::REMOTE);

    if (!isRemote)
        return TMCController::act(doc) < 0
            ? Reply::refuse(Reply::BAD_REQUEST, "the driver values do not fit") : Reply::ok();

#ifdef CAN_CONTROLLER_CANOPEN
    uint8_t nodeId = route->nodeId;
    uint8_t sub    = (uint8_t)(route->subAxis + 1);
    bool ok = true;

    log_i("Routing tmc_act to REMOTE node 0x%02X axis %u (logical %d)",
          nodeId, route->subAxis, axis);

    int v;
    v = cJsonTool::getJsonInt(doc, "msteps");
    if (v > 0) ok = CANopenModule::writeSDO_u16(nodeId, UC2_OD::TMC_MICROSTEPS,           sub, (uint16_t)v) && ok;
    v = cJsonTool::getJsonInt(doc, "rms_current");
    if (v > 0) ok = CANopenModule::writeSDO_u16(nodeId, UC2_OD::TMC_RMS_CURRENT,          sub, (uint16_t)v) && ok;
    v = cJsonTool::getJsonInt(doc, "sgthrs");
    if (v > 0) ok = CANopenModule::writeSDO_u8 (nodeId, UC2_OD::TMC_STALLGUARD_THRESHOLD, sub, (uint8_t)v)  && ok;
    v = cJsonTool::getJsonInt(doc, "semin");
    if (v > 0) ok = CANopenModule::writeSDO_u8 (nodeId, UC2_OD::TMC_COOLSTEP_SEMIN,       sub, (uint8_t)v)  && ok;
    v = cJsonTool::getJsonInt(doc, "semax");
    if (v > 0) ok = CANopenModule::writeSDO_u8 (nodeId, UC2_OD::TMC_COOLSTEP_SEMAX,       sub, (uint8_t)v)  && ok;
    v = cJsonTool::getJsonInt(doc, "blank_time");
    if (v > 0) ok = CANopenModule::writeSDO_u8 (nodeId, UC2_OD::TMC_BLANK_TIME,           sub, (uint8_t)v)  && ok;
    v = cJsonTool::getJsonInt(doc, "toff");
    if (v > 0) ok = CANopenModule::writeSDO_u8 (nodeId, UC2_OD::TMC_TOFF,                 sub, (uint8_t)v)  && ok;
    return sentTo(nodeId, ok);
#else
    return Reply::refuse(Reply::BAD_REQUEST, "axis %d is on another board, and this one has no CAN bus", axis);
#endif
#else
    return nullptr;
#endif
}

// ============================================================================
// Laser get — routing-table dispatch
// ============================================================================
cJSON* DeviceRouter::handleLaserGet(cJSON* doc) {
#ifdef LASER_CONTROLLER
    // Legacy keys (LASERxpin/LASERxval) plus a "lasers" list with value, max,
    // resolution and frequency per routed laser:
    // {"laser":{..., "lasers":[{"LASERid":1,"LASERval":0,"LASERmax":1024,"LASERRes":10,"LASERFreq":5000,...}]}}
    cJSON* resp = LaserController::get(doc);
    cJSON* lasers = cJSON_AddArrayToObject(cJSON_GetObjectItem(resp, "laser"), "lasers");
    for (uint8_t id = 0; id < 5; ++id) {
        const auto* r = UC2::RoutingTable::find(UC2::RouteEntry::LASER, id);
        if (!r || r->where == UC2::RouteEntry::OFF) continue;
        if (r->where == UC2::RouteEntry::LOCAL) {
            cJSON_AddItemToArray(lasers, LaserController::getLaserJson(id));
            continue;
        }
#ifdef CAN_CONTROLLER_CANOPEN
        // REMOTE: the slave mirrors its PWM config into OD 0x2100-0x2103 (sub = channel+1).
        uint8_t sub = r->subAxis + 1;
        uint16_t val = 0, max = 0; uint32_t freq = 0; uint8_t res = 0; size_t got = 0;
        bool ok = CANopenModule::readSDO(r->nodeId, UC2_OD::LASER_PWM_VALUE,      sub, (uint8_t*)&val,  sizeof(val),  &got)
               && CANopenModule::readSDO(r->nodeId, UC2_OD::LASER_MAX_VALUE,      sub, (uint8_t*)&max,  sizeof(max),  &got)
               && CANopenModule::readSDO(r->nodeId, UC2_OD::LASER_PWM_FREQUENCY,  sub, (uint8_t*)&freq, sizeof(freq), &got)
               && CANopenModule::readSDO(r->nodeId, UC2_OD::LASER_PWM_RESOLUTION, sub, &res,            sizeof(res),  &got);
        cJSON* l = cJSON_CreateObject();
        cJSON_AddNumberToObject(l, "LASERid", id);
        cJSON_AddNumberToObject(l, "node", r->nodeId);
        if (ok) {
            cJSON_AddNumberToObject(l, "LASERval", val);
            cJSON_AddNumberToObject(l, "LASERmax", max);
            cJSON_AddNumberToObject(l, "LASERRes", res);
            cJSON_AddNumberToObject(l, "LASERFreq", freq);
        } else {
            log_w("laser_get: SDO read failed for laser %u on node 0x%02X", id, r->nodeId);
            cJSON_AddStringToObject(l, "error", "SDO read failed");
        }
        cJSON_AddItemToArray(lasers, l);
#endif
    }
    return resp;
#else
    return nullptr;
#endif
}

// ============================================================================
// LED get — routing-table dispatch
// ============================================================================
cJSON* DeviceRouter::handleLedGet(cJSON* doc) {
#ifdef LED_CONTROLLER
    const auto* r = UC2::RoutingTable::find(UC2::RouteEntry::LED, 0);
    if (r && r->where == UC2::RouteEntry::REMOTE)
        return Reply::refuse(Reply::BAD_REQUEST, "the LED array is on another board, which cannot be read");
    return LedController::get(doc);
#else
    return nullptr;
#endif
}

// ============================================================================
// Galvo get — routing-table dispatch
// ============================================================================
cJSON* DeviceRouter::handleGalvoGet(cJSON* doc) {
#ifdef GALVO_CONTROLLER
    const auto* route = UC2::RoutingTable::find(UC2::RouteEntry::GALVO, 0);

    if (!route || route->where == UC2::RouteEntry::OFF)
        return Reply::refuse(Reply::BAD_REQUEST, "no galvo");

    if (route->where == UC2::RouteEntry::LOCAL) {
        return GalvoController::get(doc);
    } else { // REMOTE — read galvo status via SDO
#ifdef CAN_CONTROLLER_CANOPEN
        uint8_t nodeId = route->nodeId;

        // Read status word
        uint8_t statusWord = 0;
        size_t readSize = 0;
        if (!CANopenModule::readSDO(nodeId, UC2_OD::GALVO_STATUS_WORD, 0,
                                    &statusWord, sizeof(statusWord), &readSize))
            return sentTo(nodeId, false);
        cJSON* resp = Reply::ok();
        cJSON_AddBoolToObject(resp, "running", (statusWord & 0x01) != 0);
        cJSON_AddBoolToObject(resp, "scanActive", (statusWord & 0x02) != 0);
        cJSON_AddBoolToObject(resp, "scanComplete", (statusWord & 0x04) != 0);

        // Read actual position
        int32_t posX = 0, posY = 0;
        if (CANopenModule::readSDO(nodeId, UC2_OD::GALVO_ACTUAL_POSITION, 1,
                                   (uint8_t*)&posX, sizeof(posX), &readSize)) {
            cJSON_AddNumberToObject(resp, "x", posX);
        }
        if (CANopenModule::readSDO(nodeId, UC2_OD::GALVO_ACTUAL_POSITION, 2,
                                   (uint8_t*)&posY, sizeof(posY), &readSize)) {
            cJSON_AddNumberToObject(resp, "y", posY);
        }
        return resp;
#else
        return Reply::refuse(Reply::BAD_REQUEST, "the galvo is on another board, and this one has no CAN bus");
#endif
    }
#else
    return nullptr;
#endif
}

// ============================================================================
// TMC get — routing-table dispatch
// ============================================================================
cJSON* DeviceRouter::handleTmcGet(cJSON* doc) {
#ifdef TMC_CONTROLLER
    return TMCController::get(doc);
#else
    return nullptr;
#endif
}

// ============================================================================
// State act — routes restart/reboot to a remote node when "nodeId" is given,
// otherwise delegates to the local State::act handler.
// JSON shape examples:
//   {"task":"/state_act","restart":1}                — local restart
//   {"task":"/state_act","restart":1,"nodeId":11}    — restart remote node 11
// ============================================================================
cJSON* DeviceRouter::handleStateAct(cJSON* doc) {
#ifdef CAN_CONTROLLER_CANOPEN
    cJSON* nodeItem = cJSON_GetObjectItemCaseSensitive(doc, "nodeId");
    cJSON* restartItem = cJSON_GetObjectItemCaseSensitive(doc, "restart");
    bool wantRestart = restartItem
        && (cJSON_IsTrue(restartItem)
            || (cJSON_IsNumber(restartItem) && restartItem->valueint != 0));

    if (nodeItem && cJSON_IsNumber(nodeItem) && wantRestart) {
        uint8_t nodeId = (uint8_t)nodeItem->valueint;
        log_w("state_act restart -> remote node 0x%02X via SDO", nodeId);
        return sentTo(nodeId, CANopenModule::writeSDO_u8(nodeId, UC2_OD::REBOOT_COMMAND, 0x00, 1));
    }
#endif
    return State::act(doc);
}

#if defined(CAN_CONTROLLER_CANOPEN) && !defined(CANOPEN_OTA_NO_SENDER)
// ============================================================================
// /ota_start — JSON preamble that primes binary OTA receive.
//
// JSON format:
//   {"task":"/ota_start","ota":{"nodeId":11,"size":1048576,"crc32":"0xABCD1234"}}
//
// On success, OtaBinaryReceive::isActive() becomes true and SerialProcess::loop
// will divert raw Serial bytes into the receive buffer until the full
// firmware payload arrives.
// ============================================================================
static cJSON* otaError(const char* error) {
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "ota_status", "error");
    cJSON_AddStringToObject(resp, "error", error);
    return resp;
}

cJSON* DeviceRouter::handleOtaStart(cJSON* doc) {
    cJSON* otaObj = cJSON_GetObjectItem(doc, "ota");
    log_i("handleOtaStart: found ota object: %p", otaObj);
    if (!otaObj) {
        log_e("ota_start missing 'ota' object");
        return otaError("missing_ota_object");
    }

    cJSON* nodeIdItem = cJSON_GetObjectItem(otaObj, "nodeId");
    cJSON* sizeItem   = cJSON_GetObjectItem(otaObj, "size");
    if (!nodeIdItem || !cJSON_IsNumber(nodeIdItem) ||
        !sizeItem   || !cJSON_IsNumber(sizeItem)) {
        log_e("ota_start missing/invalid 'nodeId' or 'size' in ota object");
        return otaError("missing_nodeId_or_size");
    }

    // nodeId: must be a valid CANopen node ID (1..127)
    int nodeIdRaw = nodeIdItem->valueint;
    if (nodeIdRaw < 1 || nodeIdRaw > 127) {
        log_e("ota_start nodeId out of range (1..127): %d", nodeIdRaw);
        return otaError("invalid_nodeId");
    }
    else{
        log_i("ota_start nodeId: %d", nodeIdRaw);
    }
    uint8_t nodeId = (uint8_t)nodeIdRaw;

    // size: cJSON ints are 32-bit; for very large firmware (>2 GiB) the JSON
    // would have to come in as a double — read valuedouble as a fallback so
    // sizes up to 2^53 are represented losslessly.
    double sizeD = cJSON_IsNumber(sizeItem) ? sizeItem->valuedouble : 0.0;
    if (sizeD <= 0.0 || sizeD > (double)UINT32_MAX) {
        log_e("ota_start size out of range: %f", sizeD);
        return otaError("invalid_size");
    }
    uint32_t size = (uint32_t)sizeD;

    // crc32: optional — accept "0x......" / decimal string / number; 0 disables check.
    uint32_t crc32 = 0;
    cJSON* crc32Item = cJSON_GetObjectItem(otaObj, "crc32");
    if (crc32Item) {
        if (cJSON_IsString(crc32Item) && crc32Item->valuestring) {
            const char* crcStr = crc32Item->valuestring;
            // strtoul with base 0 auto-detects "0x" prefix vs decimal.
            char* endPtr = nullptr;
            unsigned long parsed = strtoul(crcStr, &endPtr, 0);
            if (endPtr == crcStr) {
                log_w("ota_start crc32 string unparseable, defaulting to 0: %s", crcStr);
            } else {
                crc32 = (uint32_t)parsed;
            }
        } else if (cJSON_IsNumber(crc32Item)) {
            // Use valuedouble — valueint is signed 32-bit and would corrupt
            // CRC values with the high bit set.
            crc32 = (uint32_t)crc32Item->valuedouble;
        } else {
            log_w("ota_start crc32 item is not a string or number, defaulting to 0");
        }
    } else {
        log_i("ota_start crc32 not provided, defaulting to 0 (no check)");
    }

    log_i("ota_start: nodeId=%u size=%u crc32=0x%08X", nodeId, size, crc32);
    // TODO: Are we certain we parse the CRC correctly?
    return OtaBinaryReceive::begin(nodeId, size, crc32);
}
#endif // CAN_CONTROLLER_CANOPEN && !CANOPEN_OTA_NO_SENDER

// ============================================================================
// Digital I/O — LOCAL or REMOTE dispatch
// ----------------------------------------------------------------------------
// Request shape (act):
//   {"task":"/digitalout_act","digitaloutid":1,"digitaloutval":1}            // LOCAL
//   {"task":"/digitalout_act","node":60,"digitaloutid":1,"digitaloutval":1}  // REMOTE
//   {"task":"/digitalout_act","node":60,"digitaloutid":2,"digitaloutval":-1} // REMOTE pulse
// Request shape (get):
//   {"task":"/digitalin_get","digitalinid":1}            // LOCAL
//   {"task":"/digitalin_get","node":60,"digitalinid":1}  // REMOTE (SDO read x2300 sub N)
// ============================================================================

// Returns the node-id from doc->"node" if present + numeric, else 0.
static uint8_t extractRemoteNode(cJSON* doc) {
    if (!doc) return 0;
    cJSON* it = cJSON_GetObjectItemCaseSensitive(doc, "node");
    if (it && cJSON_IsNumber(it)) return (uint8_t)it->valueint;
    return 0;
}

cJSON* DeviceRouter::handleDigitalOutAct(cJSON* doc) {
    uint8_t node = extractRemoteNode(doc);
    // We use literal key strings here instead of the JsonKeys.h constants
    // because those are gated behind #ifdef DIGITAL_OUT_CONTROLLER and the
    // master build (which is the primary REMOTE forwarder) does NOT define
    // DIGITAL_OUT_CONTROLLER. The keys themselves are stable JSON contract.
    int id  = cJsonTool::getJsonInt(doc, "digitaloutid");
    int val = cJsonTool::getJsonInt(doc, "digitaloutval");

#ifdef CAN_CONTROLLER_CANOPEN
    // REMOTE path: explicit "node" key on a master forces SDO forwarding.
    if (runtimeConfig.isMaster() && node > 0) {
        log_i("DR digitalout_act REMOTE  node=%u id=%d val=%d", node, id, val);
        cJSON* resp = sentTo(node, CANopenModule_setRemoteGpio(node, (uint8_t)id, val));
        cJSON_AddNumberToObject(resp, "node", node);
        cJSON_AddNumberToObject(resp, "digitaloutid", id);
        cJSON_AddNumberToObject(resp, "digitaloutval", val);
        return resp;
    }
#endif

#ifdef DIGITAL_OUT_CONTROLLER
    if (runtimeConfig.digitalOut) {
        log_i("DR digitalout_act LOCAL  id=%d val=%d", id, val);
        DigitalOutController::act(doc);
        cJSON* resp = Reply::ok();
        cJSON_AddNumberToObject(resp, "digitaloutid", id);
        cJSON_AddNumberToObject(resp, "digitaloutval", val);
        return resp;
    }
#endif
    return Reply::refuse(Reply::BAD_REQUEST, "this board has no digital outputs; name the \"node\" that has them");
}

cJSON* DeviceRouter::handleDigitalOutGet(cJSON* doc) {
    // We don't push x2301 OD reads remotely — outputs are write-only state on
    // the slave's side anyway. So /digitalout_get always runs LOCAL when
    // available, and returns an error otherwise.
#ifdef DIGITAL_OUT_CONTROLLER
    if (runtimeConfig.digitalOut)
        return DigitalOutController::get(doc);
#endif
    return Reply::refuse(Reply::BAD_REQUEST, "this board has no digital outputs");
}

// ============================================================================
// GPIO-slave collision detector — /gpio_act, /gpio_get
// ----------------------------------------------------------------------------
// On the GPIO slave itself: dispatch to GpioCanSlave locally.
// On a CAN master: forward via SDO to the remote node. The node comes from
// the JSON "node" key, falling back to pinConfig.MASTER_GPIO_SLAVE_NODE_ID so
// downstream tooling doesn't need to know the node id.
// ============================================================================
static uint8_t resolveGpioNode(cJSON* doc) {
    cJSON* it = doc ? cJSON_GetObjectItemCaseSensitive(doc, "node") : nullptr;
    if (it && cJSON_IsNumber(it)) return (uint8_t)it->valueint;
    if (pinConfig.MASTER_GPIO_SLAVE_NODE_ID > 0)
        return (uint8_t)pinConfig.MASTER_GPIO_SLAVE_NODE_ID;
    return 0;
}

#if defined(CAN_CONTROLLER_CANOPEN) && !(defined(GPIO_CAN_SLAVE_CONTROLLER) && defined(I2C_BRIDGE_CONTROLLER))
static cJSON* noGpioNode() {
    return Reply::refuse(Reply::BAD_REQUEST, "this setup has no GPIO board; name the \"node\"");
}
#endif

cJSON* DeviceRouter::handleGpioAct(cJSON* doc) {
#ifdef GPIO_CAN_SLAVE_CONTROLLER
    // GPIO slave: apply locally.
    log_i("DR gpio_act LOCAL  doc=%p", doc);
    return GpioCanSlave::act(doc);
#elif defined(CAN_CONTROLLER_CANOPEN)
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = resolveGpioNode(doc);
    if (node == 0) return noGpioNode();

    bool allOk = true;
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "node", node);

    cJSON* thr = cJSON_GetObjectItemCaseSensitive(doc, "threshold");
    if (thr && cJSON_IsNumber(thr)) {
        bool ok = CANopenModule::writeSDO_u16(node, UC2_OD::COLLISION_THRESHOLD, 0,
                                              (uint16_t)thr->valueint);
        log_i("DR gpio_act node=%u threshold=%d -> %s", node, thr->valueint, ok ? "ok" : "FAIL");
        cJSON_AddNumberToObject(resp, "threshold", thr->valueint);
        allOk &= ok;
    }
    cJSON* sens = cJSON_GetObjectItemCaseSensitive(doc, "sensitivity");
    if (sens && cJSON_IsNumber(sens)) {
        bool ok = CANopenModule::writeSDO_u8(node, UC2_OD::COLLISION_SENSITIVITY, 0,
                                             (uint8_t)sens->valueint);
        log_i("DR gpio_act node=%u sensitivity=%d -> %s", node, sens->valueint, ok ? "ok" : "FAIL");
        cJSON_AddNumberToObject(resp, "sensitivity", sens->valueint);
        allOk &= ok;
    }
    cJSON* ref = cJSON_GetObjectItemCaseSensitive(doc, "reference");
    if (ref && cJSON_IsNumber(ref)) {
        bool ok = CANopenModule::writeSDO_u16(node, UC2_OD::COLLISION_REFERENCE, 0,
                                              (uint16_t)ref->valueint);
        log_i("DR gpio_act node=%u reference=%d -> %s", node, ref->valueint, ok ? "ok" : "FAIL");
        cJSON_AddNumberToObject(resp, "reference", ref->valueint);
        allOk &= ok;
    }
    cJSON* cal = cJSON_GetObjectItemCaseSensitive(doc, "calibrate");
    if (cal && cJSON_IsNumber(cal) && cal->valueint != 0) {
        bool ok = CANopenModule::writeSDO_u8(node, UC2_OD::COLLISION_COMMAND, 0, 1);
        log_i("DR gpio_act node=%u calibrate -> %s", node, ok ? "ok" : "FAIL");
        cJSON_AddNumberToObject(resp, "calibrate", 1);
        allOk &= ok;
    }
    // "mode": "auto"|"manual" or 0|1 — write OD 0x2335 (slave picks up the change)
    cJSON* mode = cJSON_GetObjectItemCaseSensitive(doc, "mode");
    if (mode) {
        int mval = -1;
        if (cJSON_IsString(mode) && mode->valuestring)
            mval = (strcmp(mode->valuestring, "manual") == 0) ? 1 : 0;
        else if (cJSON_IsNumber(mode))
            mval = (mode->valueint != 0) ? 1 : 0;
        if (mval >= 0) {
            bool ok = CANopenModule::writeSDO_u8(node, UC2_OD::COLLISION_MODE, 0, (uint8_t)mval);
            log_i("DR gpio_act node=%u mode=%d -> %s", node, mval, ok ? "ok" : "FAIL");
            cJSON_AddNumberToObject(resp, "mode", mval);
            allOk &= ok;
        }
    }

    if (allOk) return resp;
    cJSON_Delete(resp);
    return sentTo(node, false);
#else
    return nullptr;
#endif
}

cJSON* DeviceRouter::handleGpioGet(cJSON* doc) {
#ifdef GPIO_CAN_SLAVE_CONTROLLER
    return GpioCanSlave::get(doc);
#elif defined(CAN_CONTROLLER_CANOPEN)
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = resolveGpioNode(doc);
    if (node == 0) return noGpioNode();

    auto readU16 = [&](uint16_t idx, uint8_t sub, uint16_t& out) -> bool {
        uint8_t buf[2] = {0, 0}; size_t got = 0;
        if (!CANopenModule::readSDO(node, idx, sub, buf, sizeof(buf), &got)) return false;
        out = (uint16_t)buf[0] | ((uint16_t)buf[1] << 8);
        return true;
    };
    auto readU8 = [&](uint16_t idx, uint8_t sub, uint8_t& out) -> bool {
        size_t got = 0;
        return CANopenModule::readSDO(node, idx, sub, &out, sizeof(out), &got);
    };

    uint16_t mean = 0, filtered = 0, raw = 0, reference = 0, threshold = 0, sigma = 0;
    uint8_t  sensitivity = 0, flags = 0, mode = 0;
    bool ok = true;
    ok &= readU16(UC2_OD::COLLISION_MEAN,        0, mean);
    ok &= readU16(UC2_OD::ANALOG_INPUT_VALUE,    1, filtered);
    ok &= readU16(UC2_OD::ANALOG_INPUT_VALUE,    2, raw);
    ok &= readU16(UC2_OD::COLLISION_REFERENCE,   0, reference);
    ok &= readU16(UC2_OD::COLLISION_THRESHOLD,   0, threshold);
    ok &= readU8 (UC2_OD::COLLISION_SENSITIVITY, 0, sensitivity);
    ok &= readU8 (UC2_OD::COLLISION_MODE,        0, mode);
    ok &= readU16(UC2_OD::COLLISION_SIGMA,       0, sigma);
    ok &= readU8 (UC2_OD::DIGITAL_INPUT_STATE,   4, flags);
    if (!ok) return sentTo(node, false);

    // In AUTO the reported "mean" IS the adaptive baseline; deviation is
    // |filtered - baseline|. Compute it here for display (the slave's own
    // s_deviation isn't mapped to the OD to keep the object dictionary lean).
    uint16_t baseline  = mean;
    uint16_t deviation = (filtered > baseline) ? (filtered - baseline)
                                               : (baseline - filtered);

    log_i("DR gpio_get node=%u mode=%u mean=%u sigma=%u dev=%u ref=%u thr=%u flags=0x%02X",
          node, (unsigned)mode, (unsigned)mean, (unsigned)sigma,
          (unsigned)deviation, (unsigned)reference, (unsigned)threshold, (unsigned)flags);

    cJSON* resp = cJSON_CreateObject();
    cJSON* g = cJSON_AddObjectToObject(resp, "gpio");
    if (g) {
        cJSON_AddNumberToObject(g, "node",        node);
        cJSON_AddNumberToObject(g, "mode",        mode);
        cJSON_AddNumberToObject(g, "mean",        mean);
        cJSON_AddNumberToObject(g, "baseline",    baseline);
        cJSON_AddNumberToObject(g, "sigma",       sigma);
        cJSON_AddNumberToObject(g, "deviation",   deviation);
        cJSON_AddNumberToObject(g, "filtered",    filtered);
        cJSON_AddNumberToObject(g, "raw",         raw);
        cJSON_AddNumberToObject(g, "reference",   reference);
        cJSON_AddNumberToObject(g, "threshold",   threshold);
        cJSON_AddNumberToObject(g, "sensitivity", sensitivity);
        cJSON_AddNumberToObject(g, "trip",        (flags & 0x01) ? 1 : 0);
        cJSON_AddNumberToObject(g, "estop",       (flags & 0x02) ? 1 : 0);
    }
    return resp;
#else
    return nullptr;
#endif
}

// ============================================================================
// Generic I2C passthrough — /i2c_act, /i2c_get
// ----------------------------------------------------------------------------
// One JSON request = one raw I2C transaction (optional write, optional delay,
// optional read). The register map for any device lives on the Python side;
// firmware just relays bytes. On the GPIO slave the request runs locally via
// I2cBridge::execute(); on a master it is shipped to the remote node through
// the OD (0x2350 command → 0x2351 trigger → poll → 0x2353 response).
// ============================================================================
static const uint8_t I2C_CMD_CAP   = 40; // 0x2350 capacity (must match OD)
static const uint8_t I2C_HDR_LEN   = 5;  // [addr, flags, rdLen, wrLen, delayMs]
static const uint8_t I2C_MAX_WRITE = I2C_CMD_CAP - I2C_HDR_LEN; // 35
static const uint8_t I2C_MAX_READ  = 40; // 0x2353 capacity

// Parse the common fields shared by act. Returns false (and fills err) on a
// malformed request. wr[] must hold at least I2C_MAX_WRITE bytes.
static bool parseI2cRequest(cJSON* doc, uint8_t& addr, uint8_t& flags,
                            uint8_t& rdLen, uint8_t* wr, uint8_t& wrLen,
                            uint8_t& delayMs, const char** err) {
    *err = nullptr;
    cJSON* a = cJSON_GetObjectItemCaseSensitive(doc, "addr");
    if (!a || !cJSON_IsNumber(a)) { *err = "missing \"addr\""; return false; }
    addr = (uint8_t)(a->valueint & 0x7F);

    rdLen = 0;
    cJSON* r = cJSON_GetObjectItemCaseSensitive(doc, "read");
    if (r && cJSON_IsNumber(r)) rdLen = (uint8_t)r->valueint;
    if (rdLen > I2C_MAX_READ) { *err = "read length too large (max 40)"; return false; }

    delayMs = 0;
    cJSON* d = cJSON_GetObjectItemCaseSensitive(doc, "delay");
    if (d && cJSON_IsNumber(d)) delayMs = (uint8_t)(d->valueint > 255 ? 255 : d->valueint);

    flags = 0;
    cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "stop");
    if (s && ((cJSON_IsNumber(s) && s->valueint) || cJSON_IsTrue(s))) flags |= 0x01;

    wrLen = 0;
    cJSON* w = cJSON_GetObjectItemCaseSensitive(doc, "write");
    if (w && cJSON_IsArray(w)) {
        int n = cJSON_GetArraySize(w);
        if (n > I2C_MAX_WRITE) { *err = "write length too large (max 35)"; return false; }
        for (int i = 0; i < n; i++) {
            cJSON* b = cJSON_GetArrayItem(w, i);
            wr[wrLen++] = (uint8_t)(cJSON_IsNumber(b) ? (b->valueint & 0xFF) : 0);
        }
    }
    // rdLen == 0 && wrLen == 0 is a valid address probe (bus scan): the slave
    // just issues beginTransmission/endTransmission and reports the ACK.
    return true;
}

// status 2 = done; anything else says what the chip on the I2C bus did not do.
static void addI2cResponse(cJSON* resp, uint8_t status, const uint8_t* data, uint8_t len) {
    cJSON_AddNumberToObject(resp, "status", status);
    cJSON* arr = cJSON_AddArrayToObject(resp, "data");
    if (arr) for (uint8_t i = 0; i < len; i++)
        cJSON_AddItemToArray(arr, cJSON_CreateNumber(data[i]));
}

#if defined(CAN_CONTROLLER_CANOPEN) && !defined(I2C_BRIDGE_CONTROLLER)
// What the node read last
static cJSON* i2cResult(uint8_t node) {
    uint8_t status = 0, respLen = 0; size_t got = 0;
    uint8_t data[I2C_MAX_READ] = {0};
    bool ok = CANopenModule::readSDO(node, UC2_OD::I2C_STATUS,   0, &status,  sizeof(status),  &got)
           && CANopenModule::readSDO(node, UC2_OD::I2C_RESP_LEN, 0, &respLen, sizeof(respLen), &got);
    if (respLen > sizeof(data)) respLen = sizeof(data);
    if (ok && respLen > 0)
        ok = CANopenModule::readSDO(node, UC2_OD::I2C_RESPONSE, 0, data, sizeof(data), &got);
    if (!ok) return sentTo(node, false);
    cJSON* resp = Reply::ok();
    cJSON_AddNumberToObject(resp, "node", node);
    addI2cResponse(resp, status, data, respLen);
    return resp;
}
#endif

cJSON* DeviceRouter::handleI2cAct(cJSON* doc) {
    uint8_t addr = 0, flags = 0, rdLen = 0, wrLen = 0, delayMs = 0;
    uint8_t wr[I2C_MAX_WRITE];
    const char* err = nullptr;
    if (!parseI2cRequest(doc, addr, flags, rdLen, wr, wrLen, delayMs, &err))
        return Reply::refuse(Reply::BAD_REQUEST, "%s", err);

#ifdef I2C_BRIDGE_CONTROLLER
    // GPIO slave: run the transaction locally (synchronous).
    uint8_t data[I2C_MAX_READ]; uint8_t got = 0;
    uint8_t status = I2cBridge::execute(addr, flags, rdLen, wr, wrLen, delayMs,
                                        data, sizeof(data), &got);
    cJSON* resp = cJSON_CreateObject();
    addI2cResponse(resp, status, data, got);
    return resp;
#elif defined(CAN_CONTROLLER_CANOPEN)
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = resolveGpioNode(doc);
    if (node == 0) return noGpioNode();

    // Command blob: [addr, flags, rdLen, wrLen, delayMs, wr...]. Sent full-
    // length (zero-padded) so the write matches the 0x2350 OD entry size.
    uint8_t cmd[I2C_CMD_CAP] = {0};
    cmd[0] = addr; cmd[1] = flags; cmd[2] = rdLen; cmd[3] = wrLen; cmd[4] = delayMs;
    for (uint8_t i = 0; i < wrLen; i++) cmd[I2C_HDR_LEN + i] = wr[i];

    bool ok = CANopenModule::writeSDODomain(node, UC2_OD::I2C_COMMAND, 0, cmd, sizeof(cmd));
    if (ok) ok = CANopenModule::writeSDO_u8(node, UC2_OD::I2C_TRIGGER, 0, 1);
    if (!ok) return sentTo(node, false);

    // Poll the trigger back to 0 (the slave releases it when done).
    uint32_t budgetMs = 300 + (uint32_t)delayMs;
    uint8_t trig = 1;
    uint32_t waited = 0;
    while (waited < budgetMs) {
        delay(5); waited += 5;
        size_t got = 0;
        if (!CANopenModule::readSDO(node, UC2_OD::I2C_TRIGGER, 0, &trig, sizeof(trig), &got))
            continue;
        if (trig == 0) break;
    }

    if (trig != 0)
        return Reply::refuse(Reply::UNREACHABLE, "node %u did not finish on its I2C bus in %u ms", node, (unsigned)budgetMs);
    return i2cResult(node);
#else
    return nullptr;
#endif
}

cJSON* DeviceRouter::handleI2cGet(cJSON* doc) {
    // Re-read the last response buffer without re-triggering a transaction.
#if defined(CAN_CONTROLLER_CANOPEN) && !defined(I2C_BRIDGE_CONTROLLER)
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = resolveGpioNode(doc);
    if (node == 0) return noGpioNode();
    return i2cResult(node);
#else
    return Reply::refuse(Reply::BAD_REQUEST, "i2c_act already returns the data on this board");
#endif
}

// ============================================================================
// LED panel display node (UC2_canopen_slave_ledpanel, DOCS/LED_PANEL_DISPLAY.md)
//
// A /display_act or /display_get that names a node is for a display node on the
// bus: the master writes the "display" object as JSON text to the node's 0x2A00
// (applied in the node's main loop) or reads its state word 0x2A01. Without
// "node", or with this board's own id, the command stays local (nullptr): the
// master's OLED, or the panel itself on the panel node.
// ============================================================================
#ifdef CAN_CONTROLLER_CANOPEN
static uint8_t displayNodeOf(cJSON* doc) {
    cJSON* it = doc ? cJSON_GetObjectItemCaseSensitive(doc, "node") : nullptr;
    if (!it || !cJSON_IsNumber(it)) return 0;
    int node = it->valueint;
    if (node < 1 || node > 127 || node == runtimeConfig.canNodeId) return 0;
    return (uint8_t)node;
}

static cJSON* displayRefused(uint8_t node, uint32_t abort) {
    switch (abort) {
    case 0x06070012UL: return Reply::refuse(Reply::BAD_REQUEST, "display JSON too long for node %u", node);
    case 0x08000022UL: return Reply::refuse(Reply::BUSY, "the queue of display node %u is full", node);
    case 0x06020000UL: return Reply::refuse(Reply::BAD_REQUEST, "node %u has no LED panel display", node);
    default:           return sentTo(node, false);
    }
}
#endif

cJSON* DeviceRouter::handleDisplayAct(cJSON* doc) {
#ifdef CAN_CONTROLLER_CANOPEN
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = displayNodeOf(doc);
    if (node == 0) return nullptr;              // local display answers

    cJSON* d = cJSON_GetObjectItem(doc, "display");
    if (!cJSON_IsObject(d)) return Reply::refuse(Reply::BAD_REQUEST, "no \"display\"");
    char* txt = cJSON_PrintUnformatted(d);
    if (!txt) return Reply::refuse(Reply::BUSY, "no memory for the display text");
    size_t len = strlen(txt);
    if (len > PanelLogic::JSON_MAX) {
        cJSON_free(txt);
        return Reply::refuse(Reply::BAD_REQUEST, "\"display\" is %u bytes of JSON, %u fit",
                             (unsigned)len, (unsigned)PanelLogic::JSON_MAX);
    }
    // Probe with the state word first: readSDO fails at once for a node that never announced
    // itself, and after one unanswered read (100 ms) marks it absent until it boots again. The
    // domain write has no such gate and would hold the serial task for its 2 s timeout.
    uint8_t probe[4];
    size_t probeLen = 0;
    if (!CANopenModule::readSDO(node, UC2_OD::DISPLAY_STATE, 0, probe, sizeof(probe), &probeLen)) {
        cJSON_free(txt);
        return sentTo(node, false);
    }
    // The node takes up to four texts at once and empties its queue every
    // frame (20 ms): only "queue full" is worth another try.
    uint32_t abort = 0;
    bool ok = false;
    for (int attempt = 0; attempt < 3 && !ok; attempt++) {
        if (attempt > 0) delay(30);
        ok = CANopenModule::writeSDODomain(node, UC2_OD::DISPLAY_JSON, 0,
                                           (const uint8_t*)txt, len, &abort);
        if (!ok && abort != 0x08000022UL) break;
    }
    cJSON_free(txt);
    return ok ? Reply::ok() : displayRefused(node, abort);
#else
    return nullptr;
#endif
}

cJSON* DeviceRouter::handleDisplayGet(cJSON* doc) {
#ifdef CAN_CONTROLLER_CANOPEN
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = displayNodeOf(doc);
    if (node == 0) return nullptr;              // local display answers

    uint8_t b[4] = {0};
    size_t got = 0;
    if (!CANopenModule::readSDO(node, UC2_OD::DISPLAY_STATE, 0, b, sizeof(b), &got) || got != 4)
        return sentTo(node, false);
    uint32_t w = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    PanelLogic::State st = PanelLogic::unpackState(w);
    cJSON* d = cJSON_CreateObject();
    cJSON_AddNumberToObject(d, "present", st.panelOk ? 1 : 0);
    cJSON_AddStringToObject(d, "type", "ledpanel");
    cJSON_AddStringToObject(d, "mode",
        st.mode < PanelLogic::MODE_COUNT ? PanelLogic::MODE_NAMES[st.mode] : "unknown");
    cJSON_AddNumberToObject(d, "brightness", st.brightness);
    cJSON_AddNumberToObject(d, "limited", st.limited ? 1 : 0);
    cJSON_AddNumberToObject(d, "idleFallback", st.idleFallback ? 1 : 0);
    cJSON_AddNumberToObject(d, "lastRejected", st.rejected ? 1 : 0);
    cJSON_AddNumberToObject(d, "updates", st.updates);
    cJSON_AddNumberToObject(d, "state", (double)w);
    cJSON* resp = Reply::ok();
    cJSON_AddNumberToObject(resp, "node", node);
    cJSON_AddItemToObject(resp, "display", d);
    return resp;
#else
    return nullptr;
#endif
}

cJSON* DeviceRouter::handleDigitalInGet(cJSON* doc) {
    uint8_t node = extractRemoteNode(doc);
    int id = cJsonTool::getJsonInt(doc, "digitalinid");

#ifdef CAN_CONTROLLER_CANOPEN
    if (runtimeConfig.isMaster() && node > 0) {
        // SDO read OD 0x2300 sub `id` from the remote slave. id is 1-based to
        // mirror the local API; sub 0 is the array length per CiA 301.
        uint8_t v = 0; size_t got = 0;
        if (!CANopenModule::readSDO(node, UC2_OD::DIGITAL_INPUT_STATE, (uint8_t)id, &v, sizeof(v), &got))
            return sentTo(node, false);
        cJSON* resp = Reply::ok();
        cJSON_AddNumberToObject(resp, "node", node);
        cJSON_AddNumberToObject(resp, "digitalinid", id);
        cJSON_AddNumberToObject(resp, "digitalinval", v);
        return resp;
    }
#endif

#ifdef DIGITAL_IN_CONTROLLER
    if (runtimeConfig.digitalIn)
        return DigitalInController::get(doc);
#endif
    return Reply::refuse(Reply::BAD_REQUEST, "this board has no digital input %d; name the \"node\" that has it", id);
}

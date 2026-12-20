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
#ifdef AXIS_CONTROLLER
#include "../axis/AxisController.h"
#include "../axis/EncoderMonitor.h"
#endif

#ifdef MOTOR_CONTROLLER
#include "../motor/FocusMotor.h"
#include "../motor/MotorJsonParser.h"
#endif
// QidRegistry is used by the motor, laser, LED and galvo REMOTE paths to
// emit {"qid":N,"state":"done"} acknowledgements consistent with the LOCAL
// controllers. Include it whenever any of those controllers are present.
#if defined(MOTOR_CONTROLLER) || defined(LASER_CONTROLLER) || defined(LED_CONTROLLER) || defined(GALVO_CONTROLLER)
#include "../qid/QidRegistry.h"
#endif
#ifdef LASER_CONTROLLER
#include "../laser/LaserController.h"
#include "../laser/StrobeRoute.h"
#endif
#ifdef LED_CONTROLLER
#include "../led/LedController.h"
#endif
#ifdef HOME_MOTOR
#include "../home/HomeMotor.h"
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

#include "../state/State.h"


static const char* TAG = "UC2_DR";

static uint8_t extractRemoteNode(cJSON* doc);

// ============================================================================
// Route a task to the correct handler via the routing table
// ============================================================================
cJSON* DeviceRouter::routeCommand(const char* task, cJSON* doc) {
    if (task == nullptr || doc == nullptr) return nullptr;
    log_i("DeviceRouter received task: %s", task);
#ifdef MOTOR_CONTROLLER
    if (strcmp(task, motor_act_endpoint) == 0)
        return handleMotorAct(doc);
    if (strcmp(task, motor_get_endpoint) == 0)
        return handleMotorGet(doc);
#endif
#ifdef LASER_CONTROLLER
    if (strcmp(task, laser_act_endpoint) == 0)
        return handleLaserAct(doc);
    if (strcmp(task, laser_get_endpoint) == 0)
        return handleLaserGet(doc);
#endif
#ifdef HOME_MOTOR
    if (strcmp(task, home_act_endpoint) == 0)
        return handleHomeAct(doc);
    if (strcmp(task, home_get_endpoint) == 0)
        return handleHomeGet(doc);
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
// Motor act — routing-table dispatch
//
// PR-7.7: DeviceRouter is now the single entry point for /motor_act. We first
// run all master-side config sub-parsers (enable/setpos/hardlimits/...) and
// the stage scan orchestration, then route the per-stepper drive command via
// the routing table. The previous behaviour silently dropped every config and
// stage-scan command on routed builds because SerialProcess only fell through
// to MotorJsonParser::act when DeviceRouter returned nullptr.
// ============================================================================
cJSON* DeviceRouter::handleMotorAct(cJSON* doc) {
#ifdef MOTOR_CONTROLLER
    log_i("Handling motor_act via DeviceRouter");

    int qid = cJsonTool::getJsonInt(doc, "qid");

    // ── 1. Config sub-commands — always run locally ──
    // TODO: Master-side configuration that doesn't depend on motor location. For
    // hardware-side fields (setpos, setdir) the parsers themselves apply only
    // to motors physically present on this board; remote forwarding via SDO
    // is deferred (see PR-8). joystickdir/hardlimits are master-side config.
    MotorJsonParser::parseEnableMotor(doc);          // isen
    MotorJsonParser::parseAutoEnableMotor(doc);      // isenauto
    MotorJsonParser::parseSetPosition(doc);          // setpos
    MotorJsonParser::parseMotorPinDirection(doc);    // setdir
    MotorJsonParser::parseSetHardLimits(doc);        // hardlimits
    MotorJsonParser::parseSetJoystickDirection(doc); // joystickdir
    MotorJsonParser::parseSetJoystickSpeed(doc);     // speedmult

#ifdef CAN_CONTROLLER_CANOPEN
    // Forward motor-enable to remote nodes via SDO. parseEnableMotor only
    // handles the local driver(s); without this, a master's {"isen":1} never
    // reaches a slave-mounted motor.
    {
        cJSON* isenItem = cJSON_GetObjectItemCaseSensitive(doc, "isen");
        if (isenItem) {
            uint8_t isen = (cJSON_IsTrue(isenItem)
                            || (cJSON_IsNumber(isenItem) && isenItem->valueint != 0)) ? 1 : 0;
            for (int ax = 0; ax < 4; ax++) {
                const auto* r = UC2::RoutingTable::find(UC2::RouteEntry::MOTOR, (uint8_t)ax);
                if (!r || r->where != UC2::RouteEntry::REMOTE) continue;
                CANopenModule::writeSDO_u8(r->nodeId, UC2_OD::MOTOR_ENABLE,
                                           (uint8_t)(r->subAxis + 1), isen);
            }
        }
    }

    // Forward hardlimits (enabled/polarity/clear) to remote nodes via SDO.
    // parseSetHardLimits above only updated local axes; remote axes need OD
    // writes to 0x2031/0x2032 (config) and 0x2030 (clear command).
    {
        cJSON* hardObj = cJSON_GetObjectItemCaseSensitive(doc, "hardlimits");
        if (hardObj) {
            cJSON* stprs = cJSON_GetObjectItemCaseSensitive(hardObj, "steppers");
            if (stprs && cJSON_IsArray(stprs)) {
                cJSON* stp = nullptr;
                cJSON_ArrayForEach(stp, stprs) {
                    cJSON* idItem = cJSON_GetObjectItemCaseSensitive(stp, "stepperid");
                    if (!cJSON_IsNumber(idItem)) continue;
                    int axis = idItem->valueint;
                    const auto* r = UC2::RoutingTable::find(UC2::RouteEntry::MOTOR, (uint8_t)axis);
                    if (!r || r->where != UC2::RouteEntry::REMOTE) continue;
                    uint8_t sub = (uint8_t)(r->subAxis + 1);

                    cJSON* clearItem = cJSON_GetObjectItemCaseSensitive(stp, "clear");
                    if (clearItem && cJSON_IsNumber(clearItem) && clearItem->valueint) {
                        log_i("Forward hardlimit CLEAR -> node 0x%02X axis %u",
                              r->nodeId, r->subAxis);
                        CANopenModule::writeSDO_u8(r->nodeId, UC2_OD::HARDLIMIT_COMMAND, sub, 1);
                        continue;
                    }

                    cJSON* enabledItem  = cJSON_GetObjectItemCaseSensitive(stp, "enabled");
                    cJSON* polarityItem = cJSON_GetObjectItemCaseSensitive(stp, "polarity");
                    uint8_t enabled  = enabledItem  ? (enabledItem->valueint  ? 1 : 0) : 0;
                    uint8_t polarity = polarityItem ? (polarityItem->valueint ? 1 : 0) : 0;
                    log_i("Forward hardlimit CONFIG -> node 0x%02X axis %u: en=%u pol=%u",
                          r->nodeId, r->subAxis, enabled, polarity);
                    CANopenModule::writeSDO_u8(r->nodeId, UC2_OD::HARDLIMIT_ENABLED,  sub, enabled);
                    CANopenModule::writeSDO_u8(r->nodeId, UC2_OD::HARDLIMIT_POLARITY, sub, polarity);
                }
            }
        }
    }
#endif

#ifdef STAGE_SCAN
    // Stage scanning is master-side orchestration — it issues motor.move
    // commands internally which themselves go through DeviceRouter again.
    MotorJsonParser::parseStageScan(doc);
    MotorJsonParser::parseStrobeSweep(doc);
#endif

    // ── 2. Drive command — route per stepper ──
    cJSON* motor = cJSON_GetObjectItem(doc, "motor");
    if (!motor) {
        // Config-only request (e.g. {"task":"/motor_act","isen":1}) — done.
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "qid", qid);
        cJSON_AddNumberToObject(resp, "return", 1);
        return resp;
    }
    cJSON* steppers = cJSON_GetObjectItem(motor, "steppers");
    if (!steppers || !cJSON_IsArray(steppers))
    {
        log_i("motor_act missing 'steppers' array");
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "qid", qid);
        cJSON_AddNumberToObject(resp, "return", 1);
        return resp;
    }

    cJSON* respSteppers = cJSON_CreateArray();
    int n = cJSON_GetArraySize(steppers);

    // Extract QID so TPDO-driven completion (syncRpdoToModules_master) and
    // FocusMotor::stopStepper (LOCAL completion) can report it via QidRegistry.
    int motorQid = 0;
    {
        cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
        if (qidItem && cJSON_IsNumber(qidItem)) motorQid = qidItem->valueint;
    }
    int remoteStepperCount = 0;
    int localStepperCount  = 0;

    for (int i = 0; i < n; i++) {
        cJSON* s = cJSON_GetArrayItem(steppers, i);
        cJSON* idItem = cJSON_GetObjectItem(s, "stepperid");
        if (!idItem) continue;

        int stepperid = idItem->valueint;
        if (stepperid < 0 || stepperid >= MOTOR_AXIS_COUNT) {
            ESP_LOGW(TAG, "motor %d out of range (MOTOR_AXIS_COUNT %d)", stepperid, MOTOR_AXIS_COUNT);
            continue;
        }
        const auto* route = UC2::RoutingTable::find(
            UC2::RouteEntry::MOTOR, (uint8_t)stepperid);

        if (!route || route->where == UC2::RouteEntry::OFF) {
            ESP_LOGW(TAG, "motor %d has no route", stepperid);
            continue;
        }

        cJSON* posItem     = cJSON_GetObjectItem(s, "position");
        cJSON* speedItem   = cJSON_GetObjectItem(s, "speed");
        cJSON* accelItem   = cJSON_GetObjectItem(s, "acceleration");
        cJSON* isAbsItem   = cJSON_GetObjectItem(s, "isabs");
        cJSON* isStopItem  = cJSON_GetObjectItem(s, "isStop");
        cJSON* foreverItem = cJSON_GetObjectItem(s, "isforever");

        int32_t  pos   = posItem   ? posItem->valueint   : 0;
        int32_t speed = speedItem ? speedItem->valueint : 0;
        uint32_t accel = accelItem ? (uint32_t)std::abs(accelItem->valueint) : 0;
        // cJSON_IsTrue only handles cJSON bool, not numeric 1/0 — handle both
        bool     isAbs     = isAbsItem && (cJSON_IsTrue(isAbsItem) || (cJSON_IsNumber(isAbsItem) && isAbsItem->valueint != 0));
        bool     isStop    = isStopItem && (cJSON_IsTrue(isStopItem) || (cJSON_IsNumber(isStopItem) && isStopItem->valueint != 0));
        bool     isForever = foreverItem && (cJSON_IsTrue(foreverItem) || (cJSON_IsNumber(foreverItem) && foreverItem->valueint != 0));

        // ---- axis closed-loop config keys (design v2) ------------------------
        // Optional per-stepper keys, usable standalone (no motion fields) or
        // alongside a move:
        //   "calibrate":1   -> run the encoder calibration routine on this axis
        //   "axismode":0..3 -> OPEN_LOOP / MONITOR / CORRECT / SERVO
        //   "axisreset":1..3-> clear latched fault (1=TRUST_ENCODER,
        //                      2=TRUST_STEPS, 3=FORCE_REHOME)
        // LOCAL: handed to AxisController as deferred requests (calibration is
        // blocking and runs on the main-loop task). REMOTE: forwarded as SDO
        // writes to the slave's AXIS OD block — same JSON works from the master.
        cJSON* calItem    = cJSON_GetObjectItem(s, "calibrate");
        cJSON* amodeItem  = cJSON_GetObjectItem(s, "axismode");
        cJSON* aresetItem = cJSON_GetObjectItem(s, "axisreset");
        cJSON* emonItem   = cJSON_GetObjectItem(s, "encmonitor");
        cJSON* tblItem    = cJSON_GetObjectItem(s, "enctable");

        // Per-move closed-loop override (same numbering as "axismode"):
        //   0 / false = force OPEN_LOOP for THIS move
        //   1 = MONITOR, 2 = CORRECT, 3 = SERVO
        //   true      = CORRECT (the useful "closed loop please" default)
        // Absent => use the axis's configured mode. 0xFF = no override.
        // The axis's configured mode is never changed by this key.
        cJSON* clItem = cJSON_GetObjectItem(s, "closedloop");
        uint8_t clOverride = 0xFF;
        if (clItem && cJSON_IsBool(clItem)) {
            clOverride = cJSON_IsTrue(clItem) ? 2 : 0;
        } else if (clItem && cJSON_IsNumber(clItem)) {
            int v = clItem->valueint;
            clOverride = (v >= 0 && v <= 3) ? (uint8_t)v : 0xFF;
        }
        if (calItem || amodeItem || aresetItem || emonItem || tblItem) {
            if (route->where == UC2::RouteEntry::LOCAL) {
#ifdef AXIS_CONTROLLER
                if (amodeItem && cJSON_IsNumber(amodeItem) &&
                    amodeItem->valueint >= 0 && amodeItem->valueint <= 3)
                    AxisController::requestMode(stepperid, (uint8_t)amodeItem->valueint);
                if (aresetItem && cJSON_IsNumber(aresetItem) &&
                    aresetItem->valueint >= 1 && aresetItem->valueint <= 3)
                    AxisController::requestReset(stepperid, (uint8_t)(aresetItem->valueint - 1));
                if (calItem && cJSON_IsNumber(calItem) && calItem->valueint != 0)
                    AxisController::requestCalibration(stepperid);
                // "encmonitor":<periodMs> — periodic encoder liveness reports on
                // THIS node's serial ({"encoderMonitor":...}); 0 = off.
                if (emonItem && cJSON_IsNumber(emonItem) && emonItem->valueint >= 0)
                    EncoderMonitor::setPeriod(stepperid, (uint32_t)emonItem->valueint);
                // "enctable":N — diagnostic linearity sweep of N points out and
                // back; optional "tablestep"/"tablespeed". Result arrives as one
                // {"encoderTable":{...}} event with [[steps,counts],...].
                if (tblItem && cJSON_IsNumber(tblItem) && tblItem->valueint > 0) {
                    cJSON* tsz = cJSON_GetObjectItem(s, "tablestep");
                    cJSON* tsp = cJSON_GetObjectItem(s, "tablespeed");
                    AxisController::requestEncoderTable(
                        stepperid, tblItem->valueint,
                        (tsz && cJSON_IsNumber(tsz)) ? tsz->valueint : 500,
                        (tsp && cJSON_IsNumber(tsp)) ? tsp->valueint : 2000);
                }
#else
                ESP_LOGW(TAG, "axis config keys ignored: AXIS_CONTROLLER not built");
#endif
            } else { // REMOTE
#ifdef CAN_CONTROLLER_CANOPEN
                uint8_t axNodeId = route->nodeId;
                uint8_t axSub    = (uint8_t)(route->subAxis + 1);
                if (amodeItem && cJSON_IsNumber(amodeItem))
                    CANopenModule::writeSDO_u8(axNodeId, UC2_OD::AXIS_MODE, axSub,
                                               (uint8_t)amodeItem->valueint);
                if (aresetItem && cJSON_IsNumber(aresetItem))
                    CANopenModule::writeSDO_u8(axNodeId, UC2_OD::AXIS_RESET, axSub,
                                               (uint8_t)aresetItem->valueint);
                if (calItem && cJSON_IsNumber(calItem) && calItem->valueint != 0)
                    CANopenModule::writeSDO_u8(axNodeId, UC2_OD::AXIS_CALIBRATE, axSub, 1);
                if (emonItem)
                    ESP_LOGW(TAG, "encmonitor is LOCAL-only (reports on the node's own "
                                  "serial) — send it to the slave's USB port instead");
#endif
            }
            // Config-only entry (no motion fields): acknowledge and skip the
            // move dispatch — otherwise pos would default to 0 and the axis
            // would drive to origin as a side effect.
            if (!posItem && !isStopItem && !speedItem) {
                cJSON* rs = cJSON_CreateObject();
                cJSON_AddNumberToObject(rs, "stepperid", stepperid);
                cJSON_AddNumberToObject(rs, "isDone", 1);
                cJSON_AddItemToArray(respSteppers, rs);
                continue;
            }
        }

        bool sent = true; // REMOTE: the node took the command word
        if (route->where == UC2::RouteEntry::LOCAL) {
            // Direct call into FocusMotor — no CAN involved
            log_i("Routing motor_act to LOCAL stepper %d: pos=%ld speed=%u accel=%u abs=%d stop=%d",
                     stepperid, (long)pos, speed, accel, isAbs, isStop);
            if (isStop) {
                if (FocusMotor::getData()[stepperid]) {
                    FocusMotor::getData()[stepperid]->isStop = true;
                    FocusMotor::getData()[stepperid]->isforever = false;
                    FocusMotor::getData()[stepperid]->qid = motorQid;
                    FocusMotor::startStepper(stepperid, 0);
                }
            } else {
                MotorData* d = FocusMotor::getData()[stepperid];
                if (d) {
                    d->targetPosition   = pos;
                    d->speed            = speed;
                    #ifdef USE_FASTACCEL
                    d->maxspeed         = speed;
                    #else
                    d->maxspeed         = abs(speed);   // ensure setMaxSpeed >= requested speed
                    #endif
                    d->absolutePosition = isAbs;
                    d->isforever        = isForever;
                    d->isStop           = false;
                    d->stopped          = false;
                    d->qid              = motorQid;
                    if (accel > 0) d->acceleration = accel;
                    else if (d->acceleration <= 0) d->acceleration = 40000;
#ifdef AXIS_CONTROLLER
                    // Closed-loop dispatch (design v2): a bounded move on an axis
                    // in MONITOR/CORRECT/SERVO goes through AxisController so the
                    // encoder verify/correct/servo logic runs. Jog (isforever)
                    // stays on the plain open-loop path.
                    //
                    // Per-move override: "closedloop":0 forces this ONE move open
                    // loop; 1..3 force MONITOR/CORRECT/SERVO (1 == "on" == the
                    // axis mode if already closed-loop). The axis's configured
                    // mode is not changed either way.
                    if (!isForever && (clItem || AxisController::getFeedback(stepperid).mode
                                                     != MODE_OPEN_LOOP))
                        AxisController::moveToWithMode(stepperid, pos, speed, isAbs, clOverride);
                    else
#endif
                    FocusMotor::startStepper(stepperid, 0); // TODO: Shouldn't we use stopstepper instead?
                }
            }
            localStepperCount++;
        } else { // REMOTE
#ifdef CAN_CONTROLLER_CANOPEN
            uint8_t nodeId = route->nodeId;
            uint8_t sub    = route->subAxis + 1;

            log_i("Routing motor_act to REMOTE node 0x%02X axis %u: pos=%ld speed=%u accel=%u abs=%d stop=%d",
                     nodeId, route->subAxis, (long)pos, speed, accel, isAbs, isStop);
            CANopenModule::writeSDO_i32(nodeId, UC2_OD::MOTOR_TARGET_POSITION, sub, pos);
            CANopenModule::writeSDO_u32(nodeId, UC2_OD::MOTOR_SPEED, sub, speed);
            if (accel > 0)
                CANopenModule::writeSDO_u32(nodeId, UC2_OD::MOTOR_ACCELERATION, sub, accel);
            CANopenModule::writeSDO_u8(nodeId, UC2_OD::MOTOR_IS_ABSOLUTE, sub, isAbs ? 1 : 0);
            CANopenModule::writeSDO_u8(nodeId, UC2_OD::MOTOR_IS_FOREVER, sub, isForever ? 1 : 0);

            uint8_t cmdWord = isStop
                ? (uint8_t)(1u << (route->subAxis + 4))
                : (uint8_t)(1u << route->subAxis);
            bool ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::MOTOR_COMMAND_WORD, 0x00, cmdWord);
            if (!ok) log_w("Motor SDO failed: node 0x%02X", nodeId);
            sent = ok;

            log_i("Motor cmd -> node 0x%02X axis %u: pos=%ld speed=%u abs=%d stop=%d",
                     nodeId, route->subAxis, (long)pos, speed, isAbs, isStop);

            // Store qid in FocusMotor cache so the TPDO completion callback can report it
            MotorData* rd = FocusMotor::getData()[stepperid];
            if (rd) rd->qid = motorQid;
            remoteStepperCount++;
#else
            log_w("REMOTE routing requires CANopen — motor %d ignored", stepperid);
#endif
        }

        cJSON* rs = cJSON_CreateObject();
        cJSON_AddNumberToObject(rs, "stepperid", stepperid);
        cJSON_AddNumberToObject(rs, "isDone", 0);
        if (!sent) cJSON_AddNumberToObject(rs, "sent", 0); // only on failure
        cJSON_AddItemToArray(respSteppers, rs);
    }

    // Register the QID with the total number of dispatched steppers (LOCAL +
    // REMOTE) so QidRegistry emits {"qid":N,"state":"done"} once every axis
    // signals completion (FocusMotor::stopStepper for LOCAL, TPDO callback for
    // REMOTE).
    int totalStepperCount = localStepperCount + remoteStepperCount;
    if (motorQid > 0 && totalStepperCount > 0)
        QidRegistry::registerQid(motorQid, (uint8_t)totalStepperCount);

    cJSON* resp = cJSON_CreateObject();
    cJSON_AddItemToObject(resp, "steppers", respSteppers);
    if (motorQid > 0)
        cJSON_AddNumberToObject(resp, "qid", motorQid);
    return resp;
#else
    return nullptr;
#endif
}

// ============================================================================
// Motor get — routing-table dispatch
//
// Single source of truth: SDO-read each REMOTE axis at entry and write the
// fresh value into every location the read paths and the TPDO consumer touch
// (OD_RAM, s_remoteSlaves, master's FocusMotor mirror). Without this the caches
// lag any slave-side mutation that doesn't round-trip through the master —
// most visibly homing (slave calls setPosition(0) in phase 6, the post-home 0
// takes up to one TPDO event-timer cycle (500 ms) to arrive) and direct serial
// setpos issued on a slave's own console (never round-trips at all). Cost is
// one SDO read per REMOTE axis (~10–30 ms each); acceptable for the ~1 Hz
// polling cadence ImSwitch uses.
//
// Why we also write OD_RAM (not just the cache + mirror): syncRpdoToModules_master
// runs every 1 ms on CO_tmr_task and diffs OD_RAM.x2001[slot] against
// s_remoteSlaves[slot].motorPosition. If they differ it clobbers the cache (and
// md->currentPosition) with the OD_RAM value. Writing only the cache leaves a
// race where the next tick reverts our fresh SDO value to whatever stale TPDO
// data sits in OD_RAM. Writing OD_RAM first means a tick firing mid-loop sees
// matching state and skips.
// ============================================================================
cJSON* DeviceRouter::handleMotorGet(cJSON* doc) {
#ifdef MOTOR_CONTROLLER
#ifdef CAN_CONTROLLER_CANOPEN
    for (uint8_t logicalAx = 0; logicalAx < MOTOR_AXIS_COUNT; logicalAx++) {
        const auto* route = UC2::RoutingTable::find(UC2::RouteEntry::MOTOR, logicalAx);
        if (!route || route->where != UC2::RouteEntry::REMOTE) continue;
        // Multi-axis satellites push every change within 10 ms; on firmware before
        // 2026-12-17 RPDOs from nodes 10-13 also write their 0x2001 slots, so an
        // SDO read can race.
        if (CANopenModule::isMultiAxisNode(route->nodeId)) continue;

        uint8_t sub = (uint8_t)(route->subAxis + 1);
        int32_t pos = 0;
        size_t readSize = 0;
        if (!CANopenModule::readSDO(route->nodeId, UC2_OD::MOTOR_ACTUAL_POSITION, sub,
                                    (uint8_t*)&pos, sizeof(pos), &readSize)
            || readSize != sizeof(pos)) {
            log_i("Failed to read position SDO for node 0x%02X axis %u",
                  route->nodeId, route->subAxis);
            continue; // slave unresponsive — leave the cached value alone
        }

        // Order: feedback source first, then cache, then mirror — see header comment.
        CANopenModule::setRemoteMotorPosition(route->nodeId, route->subAxis, pos);
        MotorData* md = FocusMotor::getData()[logicalAx];
        if (md) md->currentPosition = pos;
        log_i("Refreshed REMOTE motor cache: node 0x%02X axis %u pos=%ld",
              route->nodeId, route->subAxis, (long)pos);
    }
#endif

    cJSON* motor = cJSON_GetObjectItem(doc, "motor");
    // Bare {"task":"/motor_get"} (no "motor" filter) → return all local axes
    // via the existing controller. Previously this was handled by the now-
    // deleted SerialProcess fallback branch.
    if (!motor) return MotorJsonParser::get(doc);
    cJSON* steppers = cJSON_GetObjectItem(motor, "steppers");
    if (!steppers || !cJSON_IsArray(steppers)) return MotorJsonParser::get(doc);

    cJSON* respSteppers = cJSON_CreateArray();
    int n = cJSON_GetArraySize(steppers);

    for (int i = 0; i < n; i++) {
        cJSON* s = cJSON_GetArrayItem(steppers, i);
        cJSON* idItem = cJSON_GetObjectItem(s, "stepperid");
        if (!idItem) continue;

        int stepperid = idItem->valueint;
        const auto* route = UC2::RoutingTable::find(
            UC2::RouteEntry::MOTOR, (uint8_t)stepperid);

        cJSON* rs = cJSON_CreateObject();
        cJSON_AddNumberToObject(rs, "stepperid", stepperid);

        if (!route || route->where == UC2::RouteEntry::OFF) {
            cJSON_AddNumberToObject(rs, "isDone", -1);
            cJSON_AddItemToArray(respSteppers, rs);
            continue;
        }
#ifdef HOME_MOTOR
        cJSON_AddNumberToObject(rs, "homed", HomeMotor::isHomed(stepperid) ? 1 : 0);
#endif

        if (route->where == UC2::RouteEntry::LOCAL) {
            MotorData* d = (stepperid >= 0 && stepperid < MOTOR_AXIS_COUNT) ? FocusMotor::getData()[stepperid] : nullptr;
            if (d) {
                cJSON_AddNumberToObject(rs, "position", d->currentPosition);
                cJSON_AddNumberToObject(rs, "isRunning", FocusMotor::isRunning(stepperid) ? 1 : 0);
                cJSON_AddNumberToObject(rs, "isDone", FocusMotor::isRunning(stepperid) ? 0 : 1);
#ifdef AXIS_CONTROLLER
                // Closed-loop feedback (design v2) — all in steps. Present on
                // every LOCAL axis; encoderless axes report identity values
                // (measured == position, posErr == 0, axismode == 0).
                {
                    AxisFeedback afb = AxisController::getFeedback(stepperid);
                    cJSON_AddNumberToObject(rs, "measured", afb.measuredSteps);
                    cJSON_AddNumberToObject(rs, "posErr", afb.positionErrorSteps);
                    cJSON_AddNumberToObject(rs, "axismode", afb.mode);
                    cJSON_AddNumberToObject(rs, "health", afb.health);
                    cJSON_AddNumberToObject(rs, "fault", afb.fault);
                    cJSON_AddNumberToObject(rs, "calibrated", afb.calibrated ? 1 : 0);
                    cJSON_AddNumberToObject(rs, "rawCounts", (double)afb.rawCounts);
                }
#endif
            } else {
                cJSON_AddNumberToObject(rs, "isDone", -1);
            }
        } else { // REMOTE — cache was refreshed via SDO at handleMotorGet entry
#ifdef CAN_CONTROLLER_CANOPEN
            const RemoteSlaveState* slave = CANopenModule::remoteMotorState(route->nodeId, route->subAxis);
            if (slave && slave->seen) {
                cJSON_AddNumberToObject(rs, "position", slave->motorPosition);
                bool running = (slave->motorStatus & 0x01) != 0;
                cJSON_AddNumberToObject(rs, "isRunning", running ? 1 : 0);
                cJSON_AddNumberToObject(rs, "isDone",    running ? 0 : 1);
            } else {
                cJSON_AddNumberToObject(rs, "isDone", -1);
            }
#else
            ESP_LOGW(TAG, "REMOTE routing requires CANopen — motor_get %d ignored", stepperid);
            cJSON_AddNumberToObject(rs, "isDone", -1);
#endif
        }
        cJSON_AddItemToArray(respSteppers, rs);
    }

    cJSON* resp = cJSON_CreateObject();
    cJSON_AddItemToObject(resp, "steppers", respSteppers);
    cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
    if (cJSON_IsNumber(qidItem)) cJSON_AddNumberToObject(resp, "qid", qidItem->valueint);  // clients match replies by qid
    return resp;
#else
    return nullptr;
#endif
}

// ============================================================================
// Laser act — routing-table dispatch
// Mirrors the motor pattern: register the qid in QidRegistry on the master,
// fire the SDO write, and immediately report the action done. We cannot wait
// for a TPDO ack like the motor does because the laser has no
// running->stopped transition mapped to a TPDO; the SDO server on the slave
// updates OD_RAM.x2100_laser_pwm_value synchronously and the slave's
// syncRpdoToModules_slave dispatches it to LaserController on the next 1ms
// tick, so by the time the master returns the value is already (or about to
// be) applied. A spurious SDO timeout on the master does NOT mean the slave
// missed the write — the OD entry is updated as part of the SDO server state
// machine before the response frame is sent.
// ============================================================================
cJSON* DeviceRouter::handleLaserAct(cJSON* doc) {
#ifdef LASER_CONTROLLER
    // Strobed sweep: {"task":"/laser_act","LASERid":4,"strobe":{"enable":1,"delayUs":1200,"widthUs":20}}
    // Routed like any laser command (LOCAL LaserStrobe / REMOTE SDO to the node).
    // On a board with an overdrive FET (LASER_0_STROBE) the node flashes the FET.
    cJSON* strobeItem = cJSON_GetObjectItem(doc, "strobe");
    if (strobeItem && cJSON_IsObject(strobeItem)) {
        cJSON* idItem = cJSON_GetObjectItem(doc, "LASERid");
        cJSON* q = cJSON_GetObjectItem(doc, "qid");
        const int strobeQid = (q && cJSON_IsNumber(q)) ? q->valueint : 0;
        cJSON* resp = cJSON_CreateObject();
        if (!idItem || !cJSON_IsNumber(idItem)) {
            cJSON_AddNumberToObject(resp, "return", 0);
            cJSON_AddStringToObject(resp, "error", "strobe needs LASERid");
            cJSON_AddNumberToObject(resp, "qid", strobeQid);
            return resp;
        }
        cJSON* en = cJSON_GetObjectItem(strobeItem, "enable");
        cJSON* dl = cJSON_GetObjectItem(strobeItem, "delayUs");
        cJSON* wd = cJSON_GetObjectItem(strobeItem, "widthUs");
        const bool enable = !en || (cJSON_IsNumber(en) ? en->valueint != 0 : cJSON_IsTrue(en));
        const int delayUs = (dl && cJSON_IsNumber(dl)) ? std::max(0, dl->valueint) : 0;
        const int widthUs = (wd && cJSON_IsNumber(wd)) ? std::max(1, wd->valueint) : 20;
        // Bench test: {"task":"/laser_act","LASERid":0,"strobe":{"test":10,"widthUs":10,"periodMs":100}}
        // n flashes, then the strobe is off again; node-side width/duty limits apply.
        cJSON* tst = cJSON_GetObjectItem(strobeItem, "test");
        cJSON* pm  = cJSON_GetObjectItem(strobeItem, "periodMs");
        StrobeRoute::Result r = (tst && cJSON_IsNumber(tst))
            ? StrobeRoute::test(idItem->valueint, (uint32_t)std::max(1, tst->valueint),
                                (wd && cJSON_IsNumber(wd)) ? (uint32_t)widthUs : 10u,
                                (pm && cJSON_IsNumber(pm)) ? (uint32_t)std::max(0, pm->valueint) : 100u)
            : StrobeRoute::configure(idItem->valueint, enable, (uint32_t)delayUs, (uint32_t)widthUs);
        cJSON_AddItemToObject(resp, "strobe", StrobeRoute::toJson(r));
        cJSON_AddNumberToObject(resp, "return", r.ok ? 1 : 0);
        if (r.error) cJSON_AddStringToObject(resp, "error", r.error);
        cJSON_AddNumberToObject(resp, "qid", strobeQid);
        return resp;
    }

    cJSON* laserid_item = cJSON_GetObjectItem(doc, "LASERid");
    cJSON* val_item     = cJSON_GetObjectItem(doc, "LASERval");
    if (!laserid_item || !val_item) {
        log_i("Laser act missing LASERid or LASERval");
        return nullptr;
    }

    int laserid = laserid_item->valueint;
    int rawVal  = val_item->valueint;

    // Extract qid (mirrors handleMotorAct). LOCAL path registers/reports the
    // qid inside LaserController::setLaserVal already, so we only register on
    // the REMOTE path here.
    int laserQid = 0;
    cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
    if (qidItem && cJSON_IsNumber(qidItem)) laserQid = qidItem->valueint;


    const auto* route = UC2::RoutingTable::find(
        UC2::RouteEntry::LASER, (uint8_t)laserid);
    log_i("DeviceRouter handling laser_act for laser %d with value %d, route: %p", laserid, rawVal, route);
    if (!route || route->where == UC2::RouteEntry::OFF) {
        log_e("Laser %d has no route", laserid);
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "return", 0);
        return resp;
    }

    bool ok = true;
    if (route->where == UC2::RouteEntry::LOCAL) {
        log_i("Routing laser_act to LOCAL laser %d with value %d", laserid, rawVal);
        // Delegate to LaserController::act so we keep full feature parity:
        // PWM frequency/resolution, despeckle, servo mode, qid registration.
        // act() returns qid (>=0) and logs validation errors internally; we
        // treat the call as successful from the router's perspective.
        (void)LaserController::act(doc);
    } else { // REMOTE
#ifdef CAN_CONTROLLER_CANOPEN
        uint16_t pwmVal = (uint16_t)std::min(std::max(rawVal, 0), 65535);
        uint8_t  sub    = route->subAxis + 1;
        log_i("Routing laser_act to REMOTE node 0x%02X subAxis %d (OD sub 0x%02X) for laser %d with value %u",
              route->nodeId, route->subAxis, sub, laserid, (unsigned)pwmVal);

        // Register the qid BEFORE dispatching, so a fast TPDO/ack path could
        // report it back later if we ever add a laser status TPDO.
        if (laserQid > 0) QidRegistry::registerQid(laserQid, 1);

        bool sdoOk = CANopenModule::writeSDO_u16(route->nodeId, UC2_OD::LASER_PWM_VALUE, sub, pwmVal);
        if (!sdoOk) {
            // Match motor's severity (warn, not error). The OD value is
            // updated by the SDO server before the response frame is sent,
            // so a master-side timeout does NOT mean the slave missed it.
            log_w("Laser SDO write timed out: node 0x%02X sub 0x%02X (best-effort delivered)",
                  route->nodeId, sub);
        }

        // Acknowledge the qid immediately — there is no laser TPDO completion
        // to wait for. Treat the dispatch as done so the master emits
        // {"qid":N,"state":"done"} / {"qid":N,"success":1} just like motor.
        if (laserQid > 0) QidRegistry::reportActionDone(laserQid);

        // Always return success on the REMOTE path: the OD is updated as part
        // of the SDO server transaction, and the slave's syncRpdoToModules
        // will pick it up on the next tick. Reporting failure here caused the
        // host to retry needlessly even though the laser had already changed.
        ok = true;
#else
        ESP_LOGW(TAG, "REMOTE routing requires CANopen — laser %d ignored", laserid);
        ok = false;
#endif
    }

    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "return", ok ? 1 : 0);
    return resp;
#else
    return nullptr;
#endif
}

// ============================================================================
// Home act — routing-table dispatch
// Parses {"task":"/home_act", "home": {"steppers": [{"stepperid":1,
//   "timeout":20000, "speed":5000, "maxspeed":10000, "direction":1,
//   "endstoppolarity":0, "endstoprelease":0, "endoffset":0}]}, "qid":1234}
// Iterates all stepper entries and routes each to LOCAL (startHome) or REMOTE (SDO).
// ============================================================================
cJSON* DeviceRouter::handleHomeAct(cJSON* doc) {
#ifdef HOME_MOTOR
    log_i("Handling home_act via DeviceRouter");
    // {'task': '/home_act', 'home': {'steppers': [{'stepperid': 1, 'timeout': 20000, 'speed': 20000, 'direction': -1, 'endstoppolarity': 0, 'endoffset': 0}]}, 'qid': 38}
    cJSON* home = cJSON_GetObjectItem(doc, "home");
    if (!home) {
        log_w("home_act missing 'home' object");
        return nullptr;
    }
    cJSON* steppers = cJSON_GetObjectItem(home, "steppers");
    if (!steppers || !cJSON_IsArray(steppers)) {
        log_w("home_act missing 'steppers' array inside 'home'");
        return nullptr;
    }

    int qid = cJsonTool::getJsonInt(doc, "qid");

    cJSON* stp = nullptr;
    cJSON_ArrayForEach(stp, steppers) {
        cJSON* stepperid_item = cJSON_GetObjectItemCaseSensitive(stp, key_stepperid);
        if (!stepperid_item) continue;

        int stepperid = stepperid_item->valueint;
        const auto* route = UC2::RoutingTable::find(
            UC2::RouteEntry::HOME, (uint8_t)stepperid);

        if (!route || route->where == UC2::RouteEntry::OFF) {
            ESP_LOGW(TAG, "home %d has no route", stepperid);
            continue;
        }

        int homeTimeout  = cJsonTool::getJsonInt(stp, key_home_timeout);
        int homeSpeed    = cJsonTool::getJsonInt(stp, key_home_speed);
        int homeMaxspeed = cJsonTool::getJsonInt(stp, key_home_maxspeed);
        int homeDir      = cJsonTool::getJsonInt(stp, key_home_direction);
        // Default -1 (= "not supplied") so an omitted field keeps the configured
        // polarity; an explicit 0/1 is ground truth and updates hardLimitPolarity.
        int homePolarity = cJsonTool::getJsonInt(stp, key_home_endstoppolarity, -1);
        int homeRelease  = cJsonTool::getJsonInt(stp, key_home_endstoprelease);
        int homeOffset   = cJsonTool::getJsonInt(stp, key_home_endoffset);
        bool hardHome    = cJsonTool::getJsonInt(stp, key_home_hardhome) > 0;

        if (route->where == UC2::RouteEntry::LOCAL) {
            log_i("Routing home_act to LOCAL stepper %d: speed=%d dir=%d timeout=%d maxspeed=%d polarity=%d offset=%d",
                  stepperid, homeSpeed, homeDir, homeTimeout, homeMaxspeed, homePolarity, homeOffset);
            HomeMotor::startHome(stepperid, homeTimeout, homeSpeed, homeMaxspeed, homeDir, homePolarity, homeOffset, qid, hardHome);
        } else { // REMOTE
#ifdef CAN_CONTROLLER_CANOPEN
            uint8_t sub = route->subAxis + 1;
            // endoffset is NOT forwarded: existing FRAME setups send -10000 for Z with
            // direction -1, which would drive it back into the home switch (limits are
            // off while homing). Fix the host setups before passing it on.
            if (homeOffset != 0) log_w("home %d: endoffset %d ignored on a CAN axis", stepperid, homeOffset);
            log_i("Routing home_act to REMOTE node 0x%02X subAxis %d (OD sub 0x%02X) for stepper %d: speed=%d dir=%d timeout=%d release=%d polarity=%d",
                  route->nodeId, route->subAxis, sub, stepperid, homeSpeed, homeDir, homeTimeout, homeRelease, homePolarity);
            CANopenModule::writeSDO_u32(route->nodeId, UC2_OD::HOMING_SPEED, sub, (uint32_t)std::abs(homeSpeed));
            CANopenModule::writeSDO_u8 (route->nodeId, UC2_OD::HOMING_DIRECTION, sub, (uint8_t)(int8_t)homeDir);
            CANopenModule::writeSDO_u32(route->nodeId, UC2_OD::HOMING_TIMEOUT, sub, (uint32_t)homeTimeout);
            CANopenModule::writeSDO_i32(route->nodeId, UC2_OD::HOMING_ENDSTOP_RELEASE, sub, (int32_t)homeRelease);
            CANopenModule::writeSDO_u8 (route->nodeId, UC2_OD::HOMING_ENDSTOP_POLARITY, sub, (uint8_t)homePolarity);
            // 2 = hard homing. Older slaves treat any non-zero as a normal home.
            bool ok = CANopenModule::writeSDO_u8(route->nodeId, UC2_OD::HOMING_COMMAND, sub, hardHome ? 2 : 1);
            if (!ok) ESP_LOGW(TAG, "Home SDO failed: node 0x%02X", route->nodeId);

            // Arm master-side completion tracking. The slave reports its homing
            // phase back over TPDO1 (OD 0x2016); syncRpdoToModules_master watches
            // for the finished edge and emits {"home":{...},"pos":...},"qid":N} via
            // HomeMotor::sendHomeDone — identical to the LOCAL path. Caching the qid
            // and setting homeIsActive here is what that watcher (and the
            // checkAndProcessHome timeout fallback) keys off. The timeout is given
            // grace over the slave's own so the slave's push normally wins the race.
            HomeData** mhdAll = HomeMotor::getHomeData();
            if (mhdAll && stepperid >= 0 && stepperid < MOTOR_AXIS_COUNT && mhdAll[stepperid]) {
                HomeData* mhd        = mhdAll[stepperid];
                mhd->qid             = (uint16_t)qid;
                mhd->homeResultCode  = 0;
                // Hard homing = two cycles; the slave restarts its timer for the second.
                mhd->homeTimeout     = (uint32_t)homeTimeout * (hardHome ? 2 : 1) + 5000;
                mhd->homeTimeStarted = millis();
                mhd->homeIsActive    = true;
            }
#else
            ESP_LOGW(TAG, "REMOTE routing requires CANopen — home %d ignored", stepperid);
#endif
        }
    }

    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "return", 1);
    cJSON_AddNumberToObject(resp, "qid", qid);

    return resp;
#else
    return nullptr;
#endif
}

// ============================================================================
// LED act — routing-table dispatch.
// Mirrors motor/laser pattern: register qid in QidRegistry on REMOTE path and
// report done immediately (no LED status TPDO is mapped, so we cannot wait
// for an ack — the SDO server updates the slave OD synchronously).
//
// More than one LED board can sit on the bus. "node" names the one that is meant;
// without it the command goes where ROUTE_LED points (the lamp):
//   {"task":"/ledarr_act","led":{"action":"fill","r":80,"g":80,"b":80}}
//   {"task":"/ledarr_act","node":31,"led":{"action":"fill","r":80,"g":80,"b":80}}
// ============================================================================
#ifdef LED_CONTROLLER
// "node" is in the reply when the command named one. Masters older than this ignore
// the key and switch the lamp: a host recognises them by the missing "node".
static cJSON* ledReply(int result, int qid, uint8_t node) {
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "return", result);
    if (qid != 0) cJSON_AddNumberToObject(resp, "qid", qid);
    if (node > 0) cJSON_AddNumberToObject(resp, "node", node);
    return resp;
}
#endif

cJSON* DeviceRouter::handleLedAct(cJSON* doc) {
#ifdef LED_CONTROLLER
    log_i("Handling led_act via DeviceRouter");
    const auto* route = UC2::RoutingTable::find(UC2::RouteEntry::LED, 0);
    log_i("DeviceRouter found route for LED: %p", route);
    // Extract qid up-front so both LOCAL and REMOTE paths can use it.
    int ledQid = 0;
    cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
    if (qidItem && cJSON_IsNumber(qidItem)) ledQid = qidItem->valueint;

    // A named node goes past the routing table, on the master only. Any other board runs the
    // command itself and replies with its own id.
    const uint8_t namedNode     = extractRemoteNode(doc);
    const bool    forwardToNode = namedNode > 0 && runtimeConfig.isMaster();
    const uint8_t replyNode     = (namedNode == 0 || forwardToNode) ? namedNode : runtimeConfig.canNodeId;

    if (!forwardToNode && (!route || route->where == UC2::RouteEntry::OFF)) {
        log_e("led 0 has no route");
        return ledReply(0, ledQid, replyNode);
    }

    if (!forwardToNode && route->where == UC2::RouteEntry::LOCAL) {
        // LedController::act returns int; wrap into JSON response
        int result = LedController::act(doc);
        log_i("Routing led_act to LOCAL LED controller, result: %d", result);
        return ledReply(result, ledQid, replyNode);
    }
    else if (forwardToNode || route->where == UC2::RouteEntry::REMOTE) { // REMOTE
#ifdef CAN_CONTROLLER_CANOPEN
        const uint8_t nodeId = forwardToNode ? namedNode : route->nodeId;
        log_i("Routing led_act to REMOTE node 0x%02X", nodeId);
        cJSON* led = cJSON_GetObjectItem(doc, "led");
        if (!led) {
            log_e("led_act missing 'led' object");
            return ledReply(0, ledQid, replyNode);
        }

        if (pinConfig.HYBRID_LED_DUAL_OUTPUT && !forwardToNode){
            // also apply the settings to the led locally
            int result = LedController::act(doc);
            log_i("Routing led_act to LOCAL LED controller, result: %d", result);
        }

        bool ok = true;
        bool anySdoTimeout = false;

        // Register the qid before issuing any SDO writes — see laser comment.
        if (ledQid > 0) QidRegistry::registerQid(ledQid, 1);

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
                if (!jIdx || !cJSON_IsNumber(jIdx)) {
                    log_e("led_act single: missing ledIndex");
                    if (ledQid > 0) QidRegistry::reportActionDone(ledQid);
                    return ledReply(0, ledQid, replyNode);
                }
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
                bool sok = CANopenModule::writeSDO(nodeId, UC2_OD::LED_SINGLE_PIXEL, 0,
                                                   payload, sizeof(payload));
                if (ledQid > 0) QidRegistry::reportActionDone(ledQid);
                return ledReply(sok ? 1 : 0, ledQid, replyNode);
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
                bool sok = CANopenModule::writeSDO(nodeId, UC2_OD::LED_SHAPE, 0,
                                                   payload, sizeof(payload));
                if (ledQid > 0) QidRegistry::reportActionDone(ledQid);
                return ledReply(sok ? 1 : 0, ledQid, replyNode);
            }
            // Any remaining unsupported action — refuse. That includes "status": as a
            // fill it would switch the light on in its last colour.
            log_w("led_act: action '%s' not supported via REMOTE SDO routing. "
                  "Send 'led_array' for arbitrary patterns.",
                  (jAction && jAction->valuestring) ? jAction->valuestring : "?");
            if (ledQid > 0) QidRegistry::reportActionDone(ledQid);
            return ledReply(0, ledQid, replyNode);
        }

        log_i("Setting LED array mode to %u", ledMode);
        if (!CANopenModule::writeSDO_u8(nodeId, UC2_OD::LED_ARRAY_MODE, 0, ledMode)) {
            anySdoTimeout = true;
            ok = false;
        }

        // Brightness — skip subsequent SDO writes once a write has failed,
        // so an unhealthy bus doesn't cost 250 ms per remaining field.
        cJSON* br = cJSON_GetObjectItem(led, "brightness");
        if (ok && br && cJSON_IsNumber(br)) {
            uint8_t b = (uint8_t)br->valueint;
            log_i("Setting LED brightness to %u", b);
            if (!CANopenModule::writeSDO_u8(nodeId, UC2_OD::LED_BRIGHTNESS, 0, b)) { anySdoTimeout = true; ok = false; }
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
            if (!CANopenModule::writeSDO_u32(nodeId, UC2_OD::LED_UNIFORM_COLOUR, 0, colour)) { anySdoTimeout = true; ok = false; }
        }

        // Pattern
        cJSON* pat = cJSON_GetObjectItem(led, "patternId");
        if (ok && pat && cJSON_IsNumber(pat)) {
            uint8_t p = (uint8_t)pat->valueint;
            log_i("Setting LED pattern ID to %u", p);
            if (!CANopenModule::writeSDO_u8(nodeId, UC2_OD::LED_PATTERN_ID, 0, p)) { anySdoTimeout = true; ok = false; }
        }
        cJSON* patSpeed = cJSON_GetObjectItem(led, "patternSpeed");
        if (ok && patSpeed && cJSON_IsNumber(patSpeed)) {
            uint16_t s = (uint16_t)patSpeed->valueint;
            log_i("Setting LED pattern speed to %u", s);
            if (!CANopenModule::writeSDO_u16(nodeId, UC2_OD::LED_PATTERN_SPEED, 0, s)) { anySdoTimeout = true; ok = false; }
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
                    bool domOk = CANopenModule::writeSDODomain(nodeId, UC2_OD::LED_PIXEL_DATA, 0,
                                                                buf, n * 3);
                    if (!domOk) {
                        log_w("LED pixel SDO domain write timed out: node 0x%02X", nodeId);
                        anySdoTimeout = true;
                    }
                    free(buf);
                } else {
                    log_e("LED pixel array malloc failed (%d pixels)", n);
                    ok = false;
                }
            }
        }

        // Acknowledge qid like motor/laser. SDO timeouts are best-effort
        // delivered (the OD is updated by the SDO server before the response
        // frame is sent), so we report done regardless and the caller sees
        // {"qid":N,"state":"done"} consistently.
        if (anySdoTimeout) {
            log_w("LED SDO write(s) timed out: node 0x%02X (best-effort delivered)", nodeId);
        }
        if (ledQid > 0) QidRegistry::reportActionDone(ledQid);
        return ledReply(ok ? 1 : 0, ledQid, replyNode);
#else
        ESP_LOGW(TAG, "LED remote routing requires CANopen");
        return ledReply(0, ledQid, replyNode);
#endif
    }
#else
    return nullptr;
#endif
    return nullptr;
}

// ============================================================================
// Galvo act — routing-table dispatch
// ============================================================================
cJSON* DeviceRouter::handleGalvoAct(cJSON* doc) {
#ifdef GALVO_CONTROLLER
    // Echo the request qid on every response so the host's serial layer can
    // match the reply to its command (missing qid => host times out, then
    // returns an error string that the caller mistakes for a status dict).
    int qid = cJsonTool::getJsonInt(doc, "qid");
    const auto* route = UC2::RoutingTable::find(UC2::RouteEntry::GALVO, 0);

    if (!route || route->where == UC2::RouteEntry::OFF) {
        log_e("galvo 0 has no route");
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "return", 0);
        cJSON_AddNumberToObject(resp, "qid", qid);
        return resp;
    }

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
            uint8_t cmd = GALVO_CMD_STOP;
            log_i("Issuing galvo stop command to node 0x%02X", nodeId);
            ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::GALVO_COMMAND_WORD, 0, cmd);
            cJSON* resp = cJSON_CreateObject();
            cJSON_AddNumberToObject(resp, "return", ok ? 1 : 0);
            cJSON_AddNumberToObject(resp, "qid", qid);
            return resp;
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
            cJSON* resp = cJSON_CreateObject();
            if (!GalvoController::parseCircleJson(circle_obj, bits, circle, &why)) {
                cJSON_AddNumberToObject(resp, "return", 0);
                cJSON_AddStringToObject(resp, "error", why ? why : "Invalid circle");
                cJSON_AddNumberToObject(resp, "qid", qid);
                return resp;
            }
            int32_t subs[GalvoCircleSub::COUNT];
            GalvoController::circleToCan(circle, bits, subs);
            for (uint8_t s = 1; s <= GalvoCircleSub::COUNT; ++s)
                ok = CANopenModule::writeSDO_i32(nodeId, UC2_OD::GALVO_CIRCLE, s, subs[s - 1]) && ok;
            ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::GALVO_COMMAND_WORD, 0,
                                            (uint8_t)GALVO_CMD_CIRCLE) && ok;
            if (!ok) log_w("Galvo circle SDO write timed out: node 0x%02X (best-effort)", nodeId);
            log_i("Galvo circle sent to node 0x%02X: r (%u, %u), %u points, %lu us/turn",
                  nodeId, circle.rx, circle.ry, circle.points, (unsigned long)circle.period_us);
            cJSON_AddNumberToObject(resp, "return", ok ? 1 : 0);
            cJSON_AddItemToObject(resp, "circle", GalvoController::circleToJson(circle, bits, bits));
            cJSON_AddNumberToObject(resp, "qid", qid);
            return resp;
        }

        // Arbitrary point list — pack {header + points} and stream to the slave
        // via an SDO domain (segmented) write to GALVO_POINTS_DATA (0x2610). The
        // slave's OD extension reassembles it and starts an arbitrary-point scan.
        cJSON* points_arr = cJSON_GetObjectItem(doc, "points");
        if (points_arr && cJSON_IsArray(points_arr)) {
            int n = cJSON_GetArraySize(points_arr);
            if (n <= 0 || n > SCANNER_MAX_ARBITRARY_POINTS) {
                cJSON* resp = cJSON_CreateObject();
                cJSON_AddNumberToObject(resp, "return", 0);
                cJSON_AddStringToObject(resp, "error", "Invalid point count (1-256)");
                cJSON_AddNumberToObject(resp, "qid", qid);
                return resp;
            }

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
            if (!buf) {
                cJSON* resp = cJSON_CreateObject();
                cJSON_AddNumberToObject(resp, "return", 0);
                cJSON_AddStringToObject(resp, "error", "malloc failed");
                cJSON_AddNumberToObject(resp, "qid", qid);
                return resp;
            }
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
                cJSON* resp = cJSON_CreateObject();
                cJSON_AddNumberToObject(resp, "return", 0);
                cJSON_AddStringToObject(resp, "error", "Invalid point (missing x/y/dwell_us or out of range)");
                cJSON_AddNumberToObject(resp, "qid", qid);
                return resp;
            }

            log_i("Sending %d galvo points to node 0x%02X (%u bytes, trig=%u)",
                  n, nodeId, (unsigned)bufLen, (unsigned)trigMode);
            bool domOk = CANopenModule::writeSDODomain(nodeId, UC2_OD::GALVO_POINTS_DATA, 0, buf, bufLen);
            free(buf);
            if (!domOk) log_w("Galvo points SDO domain write timed out: node 0x%02X (best-effort)", nodeId);

            cJSON* resp = cJSON_CreateObject();
            cJSON_AddNumberToObject(resp, "return", domOk ? 1 : 0);
            cJSON_AddNumberToObject(resp, "point_count", n);
            cJSON_AddNumberToObject(resp, "qid", qid);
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
            uint8_t cmd = GALVO_CMD_RASTER;
            ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::GALVO_COMMAND_WORD, 0, cmd) && ok;
            // TODO: galvo should follow the motor pattern — register qid here
            // and wire syncRpdoToModules_master to call QidRegistry::reportActionDone
            // on a GALVO_STATUS_WORD running->stopped transition. The slave already
            // pushes OD_RAM.x2603_galvo_status_word via syncModulesToTpdo, but the
            // master side currently ignores it.
            if (!ok) log_w("Galvo SDO write timed out: node 0x%02X (best-effort delivered)", nodeId);

            cJSON* resp = cJSON_CreateObject();
            cJSON_AddNumberToObject(resp, "return", ok ? 1 : 0);
            cJSON_AddNumberToObject(resp, "qid", qid);
            return resp;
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

        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "return", ok ? 1 : 0);
        cJSON_AddNumberToObject(resp, "qid", qid);
        return resp;
#else
        ESP_LOGW(TAG, "Galvo remote routing requires CANopen");
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "return", 0);
        cJSON_AddNumberToObject(resp, "qid", qid);
        return resp;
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

    if (!isRemote) {
        int result = TMCController::act(doc);
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "return", result);
        return resp;
    }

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

    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "return", ok ? 1 : 0);
    return resp;
#else
    log_w("REMOTE TMC routing requires CANopen — falling back to local");
    int result = TMCController::act(doc);
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "return", result);
    return resp;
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
// Home get — routing-table dispatch
// ============================================================================
cJSON* DeviceRouter::handleHomeGet(cJSON* doc) {
#ifdef HOME_MOTOR
    // PR-7.8 Issue 7: warn if any homing axis is REMOTE.
    for (uint8_t ax = 0; ax < 4; ++ax) {
        const auto* r = UC2::RoutingTable::find(UC2::RouteEntry::HOME, ax);
        if (r && r->where == UC2::RouteEntry::REMOTE) {
            log_w("home_get: axis %u is REMOTE — get over CAN not implemented yet", ax);
            cJSON* resp = cJSON_CreateObject();
            cJSON_AddNumberToObject(resp, "return", 0);
            cJSON_AddStringToObject(resp, "error",
                "device is on remote node — get not implemented over CAN yet");
            return resp;
        }
    }
    return HomeMotor::get(doc);
#else
    return nullptr;
#endif
}

// ============================================================================
// LED get — routing-table dispatch
// ============================================================================
cJSON* DeviceRouter::handleLedGet(cJSON* doc) {
#ifdef LED_CONTROLLER
    // PR-7.8 Issue 7: warn if LED array is REMOTE.
    const auto* r = UC2::RoutingTable::find(UC2::RouteEntry::LED, 0);
    if (r && r->where == UC2::RouteEntry::REMOTE) {
        log_w("led_get: LED array is REMOTE — get over CAN not implemented yet");
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "return", 0);
        cJSON_AddStringToObject(resp, "error",
            "device is on remote node — get not implemented over CAN yet");
        return resp;
    }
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
    // Echo qid so the host serial layer can match this reply (see handleGalvoAct).
    int qid = cJsonTool::getJsonInt(doc, "qid");
    const auto* route = UC2::RoutingTable::find(UC2::RouteEntry::GALVO, 0);

    if (!route || route->where == UC2::RouteEntry::OFF) {
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "return", 0);
        cJSON_AddNumberToObject(resp, "qid", qid);
        return resp;
    }

    if (route->where == UC2::RouteEntry::LOCAL) {
        return GalvoController::get(doc);
    } else { // REMOTE — read galvo status via SDO
#ifdef CAN_CONTROLLER_CANOPEN
        uint8_t nodeId = route->nodeId;
        cJSON* resp = cJSON_CreateObject();

        // Read status word
        uint8_t statusWord = 0;
        size_t readSize = 0;
        if (CANopenModule::readSDO(nodeId, UC2_OD::GALVO_STATUS_WORD, 0,
                                   &statusWord, sizeof(statusWord), &readSize)) {
            cJSON_AddBoolToObject(resp, "running", (statusWord & 0x01) != 0);
            cJSON_AddBoolToObject(resp, "scanActive", (statusWord & 0x02) != 0);
            cJSON_AddBoolToObject(resp, "scanComplete", (statusWord & 0x04) != 0);
        } else {
            cJSON_AddBoolToObject(resp, "running", false);
        }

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

        cJSON_AddNumberToObject(resp, "return", 1);
        cJSON_AddNumberToObject(resp, "qid", qid);
        return resp;
#else
        ESP_LOGW(TAG, "Galvo remote get requires CANopen");
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "return", 0);
        cJSON_AddNumberToObject(resp, "qid", qid);
        return resp;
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
// State get — read uptime from slave UC2 OD (x2503 = uptime_seconds, VAR)
// ============================================================================
#ifdef CAN_CONTROLLER_CANOPEN
cJSON* DeviceRouter::handleStateGet(uint8_t nodeId) {
    cJSON* resp = cJSON_CreateObject();

    uint32_t uptime = 0;
    size_t readSize = 0;
    if (CANopenModule::readSDO(nodeId, UC2_OD::UPTIME_SECONDS, 0x00,
                               (uint8_t*)&uptime, 4, &readSize)) {
        cJSON_AddNumberToObject(resp, "uptime", uptime);
        cJSON_AddNumberToObject(resp, "online", 1);
    } else {
        cJSON_AddNumberToObject(resp, "online", 0);
    }

    return resp;
}
#endif // CAN_CONTROLLER_CANOPEN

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
        bool ok = CANopenModule::writeSDO_u8(nodeId, UC2_OD::REBOOT_COMMAND, 0x00, 1);
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "return", ok ? 1 : 0);
        cJSON_AddNumberToObject(resp, "nodeId", nodeId);
        return resp;
    }
#endif
    // Local handling — State::act will perform ESP.restart() or other ops
    int rc = State::act(doc);
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "return", rc);
    return resp;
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
cJSON* DeviceRouter::handleOtaStart(cJSON* doc) {
    cJSON* otaObj = cJSON_GetObjectItem(doc, "ota");
    log_i("handleOtaStart: found ota object: %p", otaObj);
    if (!otaObj) {
        log_e("ota_start missing 'ota' object");
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "ota_status", "error");
        cJSON_AddStringToObject(resp, "error", "missing_ota_object");
        return resp;
    }

    cJSON* nodeIdItem = cJSON_GetObjectItem(otaObj, "nodeId");
    cJSON* sizeItem   = cJSON_GetObjectItem(otaObj, "size");
    if (!nodeIdItem || !cJSON_IsNumber(nodeIdItem) ||
        !sizeItem   || !cJSON_IsNumber(sizeItem)) {
        log_e("ota_start missing/invalid 'nodeId' or 'size' in ota object");
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "ota_status", "error");
        cJSON_AddStringToObject(resp, "error", "missing_nodeId_or_size");
        return resp;
    }

    // nodeId: must be a valid CANopen node ID (1..127)
    int nodeIdRaw = nodeIdItem->valueint;
    if (nodeIdRaw < 1 || nodeIdRaw > 127) {
        log_e("ota_start nodeId out of range (1..127): %d", nodeIdRaw);
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "ota_status", "error");
        cJSON_AddStringToObject(resp, "error", "invalid_nodeId");
        return resp;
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
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "ota_status", "error");
        cJSON_AddStringToObject(resp, "error", "invalid_size");
        return resp;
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
        bool ok = CANopenModule_setRemoteGpio(node, (uint8_t)id, val);
        if (!ok) {
            log_w("DR digitalout_act REMOTE  node=%u id=%d val=%d -> SDO FAIL",
                  node, id, val);
        }
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "node", node);
        cJSON_AddNumberToObject(resp, "digitaloutid", id);
        cJSON_AddNumberToObject(resp, "digitaloutval", val);
        cJSON_AddBoolToObject(resp, "ok", ok);
        cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
        if (qidItem && cJSON_IsNumber(qidItem))
            cJSON_AddNumberToObject(resp, "qid", qidItem->valueint);
        return resp;
    }
#endif

    // LOCAL path: delegate to the controller. DigitalOutController::act
    // returns an int (the qid), not cJSON — wrap it into a small response so
    // callers still see {"qid":..., "ok":true} like the routed paths.
#ifdef DIGITAL_OUT_CONTROLLER
    if (runtimeConfig.digitalOut) {
        log_i("DR digitalout_act LOCAL  id=%d val=%d", id, val);
        int retQid = DigitalOutController::act(doc);
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "digitaloutid", id);
        cJSON_AddNumberToObject(resp, "digitaloutval", val);
        cJSON_AddNumberToObject(resp, "qid", retQid);
        cJSON_AddBoolToObject(resp, "ok", true);
        return resp;
    }
#endif
    log_w("DR digitalout_act: no LOCAL path (DIGITAL_OUT_CONTROLLER off) and no \"node\" routed");
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "error", "digitalout not available locally and no remote node specified");
    cJSON_AddNumberToObject(resp, "digitaloutid", id);
    cJSON_AddNumberToObject(resp, "digitaloutval", val);
    return resp;
}

cJSON* DeviceRouter::handleDigitalOutGet(cJSON* doc) {
    // We don't push x2301 OD reads remotely — outputs are write-only state on
    // the slave's side anyway. So /digitalout_get always runs LOCAL when
    // available, and returns an error otherwise.
#ifdef DIGITAL_OUT_CONTROLLER
    if (runtimeConfig.digitalOut)
        return DigitalOutController::get(doc);
#endif
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "error", "digitalout_get not available locally");
    return resp;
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

cJSON* DeviceRouter::handleGpioAct(cJSON* doc) {
#ifdef GPIO_CAN_SLAVE_CONTROLLER
    // GPIO slave: apply locally.
    log_i("DR gpio_act LOCAL  doc=%p", doc);
    return GpioCanSlave::act(doc);
#elif defined(CAN_CONTROLLER_CANOPEN)
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = resolveGpioNode(doc);
    if (node == 0) {
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "error",
            "no GPIO slave node configured (MASTER_GPIO_SLAVE_NODE_ID) and no \"node\" given");
        return resp;
    }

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
        cJSON_AddBoolToObject(resp, "calibrate", ok);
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

    cJSON_AddBoolToObject(resp, "ok", allOk);
    cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
    if (qidItem && cJSON_IsNumber(qidItem))
        cJSON_AddNumberToObject(resp, "qid", qidItem->valueint);
    return resp;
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
    if (node == 0) {
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "error",
            "no GPIO slave node configured (MASTER_GPIO_SLAVE_NODE_ID) and no \"node\" given");
        return resp;
    }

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

    // In AUTO the reported "mean" IS the adaptive baseline; deviation is
    // |filtered - baseline|. Compute it here for display (the slave's own
    // s_deviation isn't mapped to the OD to keep the object dictionary lean).
    uint16_t baseline  = mean;
    uint16_t deviation = (filtered > baseline) ? (filtered - baseline)
                                               : (baseline - filtered);

    log_i("DR gpio_get node=%u ok=%d mode=%u mean=%u sigma=%u dev=%u ref=%u thr=%u flags=0x%02X",
          node, ok, (unsigned)mode, (unsigned)mean, (unsigned)sigma,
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
    cJSON_AddBoolToObject(resp, "ok", ok);
    cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
    if (qidItem && cJSON_IsNumber(qidItem))
        cJSON_AddNumberToObject(resp, "qid", qidItem->valueint);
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

static void addI2cResponse(cJSON* resp, uint8_t status, const uint8_t* data,
                           uint8_t len, cJSON* doc) {
    cJSON_AddNumberToObject(resp, "status", status);
    cJSON_AddBoolToObject(resp, "ok", status == 0x02);
    cJSON* arr = cJSON_AddArrayToObject(resp, "data");
    if (arr) for (uint8_t i = 0; i < len; i++)
        cJSON_AddItemToArray(arr, cJSON_CreateNumber(data[i]));
    cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
    if (qidItem && cJSON_IsNumber(qidItem))
        cJSON_AddNumberToObject(resp, "qid", qidItem->valueint);
}

cJSON* DeviceRouter::handleI2cAct(cJSON* doc) {
    uint8_t addr = 0, flags = 0, rdLen = 0, wrLen = 0, delayMs = 0;
    uint8_t wr[I2C_MAX_WRITE];
    const char* err = nullptr;
    if (!parseI2cRequest(doc, addr, flags, rdLen, wr, wrLen, delayMs, &err)) {
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "error", err ? err : "bad request");
        return resp;
    }

#ifdef I2C_BRIDGE_CONTROLLER
    // GPIO slave: run the transaction locally (synchronous).
    uint8_t data[I2C_MAX_READ]; uint8_t got = 0;
    uint8_t status = I2cBridge::execute(addr, flags, rdLen, wr, wrLen, delayMs,
                                        data, sizeof(data), &got);
    cJSON* resp = cJSON_CreateObject();
    addI2cResponse(resp, status, data, got, doc);
    return resp;
#elif defined(CAN_CONTROLLER_CANOPEN)
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = resolveGpioNode(doc);
    if (node == 0) {
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "error",
            "no GPIO slave node configured (MASTER_GPIO_SLAVE_NODE_ID) and no \"node\" given");
        return resp;
    }

    // Command blob: [addr, flags, rdLen, wrLen, delayMs, wr...]. Sent full-
    // length (zero-padded) so the write matches the 0x2350 OD entry size.
    uint8_t cmd[I2C_CMD_CAP] = {0};
    cmd[0] = addr; cmd[1] = flags; cmd[2] = rdLen; cmd[3] = wrLen; cmd[4] = delayMs;
    for (uint8_t i = 0; i < wrLen; i++) cmd[I2C_HDR_LEN + i] = wr[i];

    bool ok = CANopenModule::writeSDODomain(node, UC2_OD::I2C_COMMAND, 0, cmd, sizeof(cmd));
    if (ok) ok = CANopenModule::writeSDO_u8(node, UC2_OD::I2C_TRIGGER, 0, 1);
    if (!ok) {
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "node", node);
        cJSON_AddStringToObject(resp, "error", "SDO write to I2C bridge failed");
        return resp;
    }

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

    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "node", node);
    if (trig != 0) {
        cJSON_AddStringToObject(resp, "error", "I2C bridge timeout");
        cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
        if (qidItem && cJSON_IsNumber(qidItem))
            cJSON_AddNumberToObject(resp, "qid", qidItem->valueint);
        return resp;
    }

    uint8_t status = 0, respLen = 0; size_t got = 0;
    CANopenModule::readSDO(node, UC2_OD::I2C_STATUS,   0, &status,  sizeof(status),  &got);
    CANopenModule::readSDO(node, UC2_OD::I2C_RESP_LEN, 0, &respLen, sizeof(respLen), &got);
    uint8_t data[I2C_MAX_READ] = {0};
    if (respLen > sizeof(data)) respLen = sizeof(data);
    if (respLen > 0)
        CANopenModule::readSDO(node, UC2_OD::I2C_RESPONSE, 0, data, sizeof(data), &got);
    addI2cResponse(resp, status, data, respLen, doc);
    return resp;
#else
    return nullptr;
#endif
}

cJSON* DeviceRouter::handleI2cGet(cJSON* doc) {
    // Re-read the last response buffer without re-triggering a transaction.
#if defined(CAN_CONTROLLER_CANOPEN) && !defined(I2C_BRIDGE_CONTROLLER)
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = resolveGpioNode(doc);
    if (node == 0) {
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "error", "no GPIO slave node configured");
        return resp;
    }
    uint8_t status = 0, respLen = 0; size_t got = 0;
    CANopenModule::readSDO(node, UC2_OD::I2C_STATUS,   0, &status,  sizeof(status),  &got);
    CANopenModule::readSDO(node, UC2_OD::I2C_RESP_LEN, 0, &respLen, sizeof(respLen), &got);
    uint8_t data[I2C_MAX_READ] = {0};
    if (respLen > sizeof(data)) respLen = sizeof(data);
    if (respLen > 0)
        CANopenModule::readSDO(node, UC2_OD::I2C_RESPONSE, 0, data, sizeof(data), &got);
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "node", node);
    addI2cResponse(resp, status, data, respLen, doc);
    return resp;
#else
    // On the GPIO slave itself, /i2c_get is a no-op stub — /i2c_act already
    // returns the data inline. Return the last status only.
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "info", "use /i2c_act; it returns data inline");
    return resp;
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

static cJSON* displayReply(uint8_t node, cJSON* doc) {
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "node", node);
    cJSON* q = cJSON_GetObjectItem(doc, "qid");
    if (q && cJSON_IsNumber(q)) cJSON_AddNumberToObject(resp, "qid", q->valueint);
    return resp;
}

static const char* displayAbortText(uint32_t abort) {
    switch (abort) {
    case 0x06070012UL: return "display JSON too long for the node";
    case 0x08000022UL: return "display node busy (its queue is full)";
    case 0x06020000UL: return "node has no LED panel display (no object 0x2A00)";
    case 0x05040000UL: return "no answer from the display node";
    default:           return "SDO write to the display node failed";
    }
}
#endif

cJSON* DeviceRouter::handleDisplayAct(cJSON* doc) {
#ifdef CAN_CONTROLLER_CANOPEN
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = displayNodeOf(doc);
    if (node == 0) return nullptr;              // local display answers

    cJSON* resp = displayReply(node, doc);
    cJSON* d = cJSON_GetObjectItem(doc, "display");
    if (!d || !cJSON_IsObject(d)) {
        cJSON_AddStringToObject(resp, "error", "missing \"display\" object");
        return resp;
    }
    char* txt = cJSON_PrintUnformatted(d);
    if (!txt) {
        cJSON_AddStringToObject(resp, "error", "out of memory");
        return resp;
    }
    size_t len = strlen(txt);
    if (len > PanelLogic::JSON_MAX) {
        cJSON_free(txt);
        cJSON_AddStringToObject(resp, "error", "display object longer than 1000 bytes as JSON");
        cJSON_AddNumberToObject(resp, "length", (double)len);
        return resp;
    }
    // Probe with the state word first: readSDO fails at once for a node that never announced
    // itself, and after one unanswered read (100 ms) marks it absent until it boots again. The
    // domain write has no such gate and would hold the serial task for its 2 s timeout.
    uint8_t probe[4];
    size_t probeLen = 0;
    if (!CANopenModule::readSDO(node, UC2_OD::DISPLAY_STATE, 0, probe, sizeof(probe), &probeLen)) {
        cJSON_free(txt);
        cJSON_AddStringToObject(resp, "error", "display node not on the bus (no answer to 0x2A01)");
        return resp;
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
    if (ok) {
        cJSON_AddNumberToObject(resp, "success", 1);
    } else {
        cJSON_AddStringToObject(resp, "error", displayAbortText(abort));
        if (abort != 0) cJSON_AddNumberToObject(resp, "abort", (double)abort);
    }
    return resp;
#else
    return nullptr;
#endif
}

cJSON* DeviceRouter::handleDisplayGet(cJSON* doc) {
#ifdef CAN_CONTROLLER_CANOPEN
    if (!runtimeConfig.isMaster()) return nullptr;
    uint8_t node = displayNodeOf(doc);
    if (node == 0) return nullptr;              // local display answers

    cJSON* resp = displayReply(node, doc);
    uint8_t b[4] = {0};
    size_t got = 0;
    if (!CANopenModule::readSDO(node, UC2_OD::DISPLAY_STATE, 0, b, sizeof(b), &got) || got != 4) {
        cJSON_AddStringToObject(resp, "error", "no display state from the node (0x2A01)");
        return resp;
    }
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
        bool ok = CANopenModule::readSDO(node, 0x2300, (uint8_t)id,
                                         &v, sizeof(v), &got);
        log_i("DR digitalin_get REMOTE  node=%u id=%d -> ok=%d val=%u",
              node, id, ok, (unsigned)v);
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "node", node);
        cJSON_AddNumberToObject(resp, "digitalinid", id);
        cJSON_AddNumberToObject(resp, "digitalinval", ok ? v : 0);
        cJSON_AddBoolToObject(resp, "ok", ok);
        cJsonTool::setJsonInt(
            resp,
            "qid",
            cJsonTool::getJsonInt(doc, "qid")
        );
        return resp;
    }
#endif

#ifdef DIGITAL_IN_CONTROLLER
    if (runtimeConfig.digitalIn)
        return DigitalInController::get(doc);
#endif
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "error", "digitalin_get not available locally and no remote node specified");
    cJSON_AddNumberToObject(resp, "digitalinid", id);
    cJsonTool::setJsonInt(
        resp,
        "qid",
        cJsonTool::getJsonInt(doc, "qid")
    );
    return resp;
}

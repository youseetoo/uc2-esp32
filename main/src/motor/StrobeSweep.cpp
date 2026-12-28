#include <PinConfig.h>
#include "StrobeSweep.h"
#include "StrobeSweepLogic.h"
#include "SyncLatch.h"
#include "Motion.h"
#include "Arduino.h"
#include "../../cJsonTool.h"
#include "../canopen/RoutingTable.h"
#include "../serial/Reply.h"
#include "../serial/SerialProcess.h"
#include "../laser/PulseOut.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#ifdef LASER_CONTROLLER
#include "../laser/StrobeRoute.h"
#include "../laser/LaserStrobe.h"
#endif
#ifdef CAN_CONTROLLER_CANOPEN
#include "../canopen/SyncHook.h"
#include "../canopen/CANopenModule.h"
#include "../canopen/UC2_OD_Indices.h"
#endif

namespace StrobeSweep
{
    namespace L = StrobeSweepLogic;

    static const int kCameraTimerGroup = 1;
    static const int kCameraTimerIndex = 1;

    struct PosEntry
    {
        uint16_t n;
        int32_t x;
    };

    struct Outcome
    {
        MotionEnd end = MotionEnd::Reached;
        const char *error = nullptr; // for people, when the end is Error
        uint32_t frames = 0;
        uint32_t positions = 0;
        bool laserUsed = false;
        bool strobeConfigured = false;
        bool latchOn = false;
        bool motorRemote = false;
        uint8_t motorNode = 0;
        uint8_t motorSub = 1;
    };

    static L::Params s_params;
    static PulseOut s_camera;
    static QueueHandle_t s_posQueue = nullptr;
    static volatile uint32_t s_frameNo = 0;      // frames triggered (TX success or local tick)
    static volatile uint32_t s_cameraPulses = 0; // pulses actually started
    static volatile bool s_laserLocal = false;
    static volatile bool s_latchLocal = false;
    static volatile int s_axis = 1;
    static volatile uint8_t s_motorNode = 0;
    static volatile uint32_t s_trigUs = 100;

    static void pushPosition(uint16_t n, int32_t x)
    {
        if (s_posQueue == nullptr)
            return;
        PosEntry e{n, x};
        xQueueSend(s_posQueue, &e, 0);
    }

    // One frame at trigger time t: camera pulse now, local flash after its
    // delay, local position latch. Runs in the CAN task (SYNC TX success) or
    // in the sweep task (all-local sweep).
    static void frameAt(int64_t t)
    {
        const uint32_t n = s_frameNo + 1;
        s_frameNo = n;
        if (s_camera.started() && s_camera.fire(0, s_trigUs))
            s_cameraPulses = s_cameraPulses + 1;
#ifdef LASER_CONTROLLER
        if (s_laserLocal)
            LaserStrobe::fireFrom(t);
#endif
        if (s_latchLocal)
            pushPosition((uint16_t)n, SyncLatch::livePosition(s_axis));
    }

#ifdef CAN_CONTROLLER_CANOPEN
    static void onSyncTx(int64_t t, void *)
    {
        frameAt(t);
    }

    static void onPosition(uint8_t node, int32_t pos, uint16_t count, void *)
    {
        if (node == s_motorNode)
            pushPosition(count, pos);
    }

    // Latch on/off on a motor node; enabling writes 0 first so the node
    // resets its count (it polls the object every millisecond).
    static bool setRemoteLatch(uint8_t node, uint8_t sub, bool en)
    {
        uint8_t v = 0;
        size_t n = 0;
        if (!CANopenModule::readSDO(node, UC2_OD::MOTOR_SYNC_LATCH_ENABLE, sub, &v, 1, &n))
            return false;
        if (en)
        {
            CANopenModule::writeSDO_u8(node, UC2_OD::MOTOR_SYNC_LATCH_ENABLE, sub, 0);
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        CANopenModule::writeSDO_u8(node, UC2_OD::MOTOR_SYNC_LATCH_ENABLE, sub, en ? 1 : 0);
        vTaskDelay(pdMS_TO_TICKS(10));
        v = 0;
        return CANopenModule::readSDO(node, UC2_OD::MOTOR_SYNC_LATCH_ENABLE, sub, &v, 1, &n) && ((v != 0) == en);
    }
#endif

    static void flushBatch(L::ReportBatch &b)
    {
        if (b.count == 0)
            return;
        cJSON *report = cJSON_CreateObject();
        cJSON *n = cJSON_AddArrayToObject(report, "n");
        cJSON *x = cJSON_AddArrayToObject(report, "x");
        for (int i = 0; i < b.count; ++i)
        {
            cJSON_AddItemToArray(n, cJSON_CreateNumber(b.n[i]));
            cJSON_AddItemToArray(x, cJSON_CreateNumber(b.x[i]));
        }
        SerialProcess::event("sweep", report);
        b.clear();
    }

    static void drain(L::ReportBatch &b, int batchSize, Outcome &o)
    {
        PosEntry e;
        while (s_posQueue != nullptr && xQueueReceive(s_posQueue, &e, 0) == pdTRUE)
        {
            o.positions++;
            if (b.push(e.n, e.x, batchSize))
                flushBatch(b);
        }
    }

    static const UC2::RouteEntry *laserRoute(int laser)
    {
        const UC2::RouteEntry *r = UC2::RoutingTable::find(UC2::RouteEntry::LASER, (uint8_t)laser);
#ifndef CAN_CONTROLLER_CANOPEN
        if (r && r->where == UC2::RouteEntry::REMOTE)
            return nullptr;
#endif
        return r && r->where != UC2::RouteEntry::OFF ? r : nullptr;
    }

    static void fail(Outcome &o, const char *error)
    {
        o.end = MotionEnd::Error;
        o.error = error;
    }

    static void runSweep(const L::Params &p, Outcome &o)
    {
        const UC2::RouteEntry *mr = Motion::routeOf(p.axis);
        o.motorRemote = mr->where == UC2::RouteEntry::REMOTE;
        o.motorNode = mr->nodeId;
        o.motorSub = (uint8_t)(mr->subAxis + 1);
        o.laserUsed = p.laser >= 0;
        const bool laserRemote = o.laserUsed && laserRoute(p.laser)->where == UC2::RouteEntry::REMOTE;

        const bool useCan = L::needsCanSync(o.laserUsed, laserRemote, p.latch, o.motorRemote);
#ifdef LASER_CONTROLLER
        if (o.laserUsed && p.delayUs >= 0)
        {
            StrobeRoute::Result r = StrobeRoute::configure(p.laser, true, (uint32_t)p.delayUs, (uint32_t)p.widthUs);
            if (!r.ok)
            {
                fail(o, r.error ? r.error : "strobe configuration failed");
                return;
            }
            o.strobeConfigured = true;
        }
        s_laserLocal = o.laserUsed && !laserRemote;
#endif

        if (p.latch)
        {
            if (o.motorRemote)
            {
#ifdef CAN_CONTROLLER_CANOPEN
                o.latchOn = setRemoteLatch(o.motorNode, o.motorSub, true);
                if (!o.latchOn)
                    log_w("strobesweep: motor node 0x%02X has no position latch (firmware too old); positions not reported",
                          o.motorNode);
#endif
            }
            else
            {
                o.latchOn = true;
                s_latchLocal = true;
            }
        }

        if (pinConfig.CAMERA_TRIGGER_PIN >= 0)
        {
            if (!s_camera.begin(kCameraTimerGroup, kCameraTimerIndex, pinConfig.CAMERA_TRIGGER_PIN,
                                !pinConfig.CAMERA_TRIGGER_INVERTED))
                log_e("strobesweep: camera trigger timer unavailable");
        }
        else
        {
            log_w("strobesweep: no CAMERA_TRIGGER_PIN, the camera is not triggered");
        }

        if (s_posQueue == nullptr)
            s_posQueue = xQueueCreate(128, sizeof(PosEntry));
        else
            xQueueReset(s_posQueue);

#ifdef CAN_CONTROLLER_CANOPEN
        if (useCan)
        {
            SyncHook::addTxCallback(onSyncTx, nullptr);
            if (o.motorRemote && o.latchOn)
            {
                s_motorNode = o.motorNode;
                SyncHook::setPositionCallback(onPosition, nullptr);
            }
        }
#endif

        int32_t start = 0;
        Motion::position(p.axis, start);
        MotionEnd motion = MotionEnd::Reached; // Open while the axis moves
        int handle = -1;
        if (p.target != start && p.speed > 0)
        {
            Motion::AxisCommand move;
            move.axis = p.axis;
            move.motor.kind = MotorCommand::Move;
            move.motor.target = p.target;
            move.motor.speed = p.speed;
            move.motor.acceleration = p.accel;
            motion = Motion::scanMove(&move, 1, handle);
        }

        log_i("strobesweep: axis %d %ld -> %ld at %ld steps/s, period %lu us, laser %d (%s), latch %d (%s), %s",
              p.axis, (long)start, (long)p.target, (long)p.speed, (unsigned long)p.periodUs, p.laser,
              laserRemote ? "remote" : "local", (int)o.latchOn, o.motorRemote ? "remote" : "local",
              useCan ? "SYNC over CAN" : "local trigger");

        L::ReportBatch batch;
        const int64_t t0 = esp_timer_get_time();
        const int64_t deadline = t0 + L::timeoutUs(p.maxFrames, p.periodUs);
        int64_t next = t0;
        for (;;)
        {
            if (motion == MotionEnd::Open)
                motion = Motion::ended(handle);
            if (motion != MotionEnd::Open && motion != MotionEnd::Reached)
                break;
            const int64_t now = esp_timer_get_time();
            const L::Exit e = L::exitReason(Motion::scanStopped(), p.maxFrames, o.frames,
                                            motion != MotionEnd::Open, now > deadline);
            if (e == L::Exit::Timeout)
                fail(o, "the frames do not get out");
            if (e != L::Exit::Continue)
                break;

            if (now >= next)
            {
#ifdef CAN_CONTROLLER_CANOPEN
                if (useCan)
                {
                    if (SyncHook::sendSync())
                        o.frames++;
                }
                else
#endif
                {
                    frameAt(now);
                    o.frames++;
                }
                next = L::nextTick(next, now, p.periodUs);
            }
            drain(batch, p.report, o);
            vTaskDelay(1);
        }

        if (motion == MotionEnd::Open && o.end == MotionEnd::Reached && !Motion::scanStopped())
            motion = Motion::wait(handle); // all frames are taken, the axis goes on to its target
        if (motion != MotionEnd::Open && motion != MotionEnd::Reached)
            o.end = motion;

        // Last SYNC still leaving, last TPDO3 still arriving.
        const int64_t tailEnd = esp_timer_get_time() + 50000;
        while (esp_timer_get_time() < tailEnd)
        {
            drain(batch, p.report, o);
            vTaskDelay(1);
        }
        flushBatch(batch);
    }

    static void sweepTask(void *)
    {
        const L::Params p = s_params;
        Outcome o;
        s_frameNo = 0;
        s_cameraPulses = 0;
        s_laserLocal = false;
        s_latchLocal = false;
        s_axis = p.axis;
        s_motorNode = 0;
        s_trigUs = p.trigUs;

        runSweep(p, o);

#ifdef CAN_CONTROLLER_CANOPEN
        SyncHook::removeTxCallback(onSyncTx, nullptr);
        SyncHook::setPositionCallback(nullptr, nullptr);
#endif
        s_laserLocal = false;
        s_latchLocal = false;

        long flashes = -1;
#ifdef LASER_CONTROLLER
        if (o.strobeConfigured)
        {
            StrobeRoute::Result r = StrobeRoute::configure(p.laser, false, 0, 0);
            flashes = (long)r.count;
            if (!r.ok && o.end == MotionEnd::Reached)
                fail(o, r.error);
        }
        else if (o.laserUsed)
        {
            StrobeRoute::Result r = StrobeRoute::status(p.laser);
            if (r.ok)
                flashes = (long)r.count;
        }
#endif
#ifdef CAN_CONTROLLER_CANOPEN
        if (o.motorRemote && o.latchOn)
            setRemoteLatch(o.motorNode, o.motorSub, false);
#endif
        s_camera.end();

        if (s_cameraPulses == 0 && o.end == MotionEnd::Reached)
            fail(o, "the camera got no trigger");
        if (Motion::scanStopped())
            o.end = MotionEnd::Stopped;
        cJSON *fields = cJSON_CreateObject();
        cJSON_AddNumberToObject(fields, "frames", o.frames);
        cJSON_AddNumberToObject(fields, "camera", s_cameraPulses);
        cJSON_AddNumberToObject(fields, "flashes", flashes);
        cJSON_AddNumberToObject(fields, "positions", o.positions);
        cJSON_AddNumberToObject(fields, "latch", o.latchOn ? 1 : 0);
        cJSON_AddNumberToObject(fields, "strobe", (o.strobeConfigured || o.laserUsed) ? 1 : 0);
        if (o.end == MotionEnd::Error && o.error)
            cJSON_AddStringToObject(fields, "message", o.error);
        log_i("strobesweep done: %lu frames, %lu camera pulses, %ld flashes, %lu positions, %s",
              (unsigned long)o.frames, (unsigned long)s_cameraPulses, flashes, (unsigned long)o.positions,
              motionEndWord(o.end));
        Motion::scanEnd(o.end, fields);
        vTaskDelete(NULL);
    }

    cJSON *act(cJSON *o, int qid)
    {
        if (cJsonTool::getJsonBool(o, "stopped"))
            return Motion::scanStop();

        L::Params p;
        p.axis = cJsonTool::getJsonInt(o, "axis", 1);
        p.target = cJsonTool::getJsonInt(o, "target", 0);
        p.speed = cJsonTool::getJsonInt(o, "speed", 20000);
        p.accel = cJsonTool::getJsonInt(o, "acceleration", 0);
        p.periodUs = (uint32_t)max(0, cJsonTool::getJsonInt(o, "periodUs", 33333));
        p.trigUs = (uint32_t)max(0, cJsonTool::getJsonInt(o, "trigUs", (int)pinConfig.STROBE_TRIGGER_US));
        p.laser = cJsonTool::getJsonInt(o, "laser", -1);
        p.delayUs = cJsonTool::getJsonInt(o, "delayUs", -1);
        p.widthUs = cJsonTool::getJsonInt(o, "widthUs", -1);
        p.latch = cJsonTool::getJsonInt(o, "latch", 1) != 0;
        p.report = cJsonTool::getJsonInt(o, "report", 16);
        p.maxFrames = (uint32_t)max(0, cJsonTool::getJsonInt(o, "maxFrames", 0));

        if (const char *wrong = L::validate(p))
            return Reply::refuse(Reply::BAD_REQUEST, "%s", wrong);
#ifdef LASER_CONTROLLER
        if (p.laser >= 0 && laserRoute(p.laser) == nullptr)
            return Reply::refuse(Reply::BAD_REQUEST, "there is no laser %d", p.laser);
#else
        if (p.laser >= 0)
            return Reply::refuse(Reply::BAD_REQUEST, "this firmware is built without lasers");
#endif
        if (cJSON *refusal = Motion::scanStart(qid, (uint16_t)(1u << p.axis)))
            return refusal;
        s_params = p;
        if (xTaskCreate(sweepTask, "strobeSweep", 6144, NULL, 3, NULL) == pdPASS)
            return Reply::ok();
        Motion::scanCancel();
        return Reply::refuse(Reply::BUSY, "no memory for the sweep");
    }
}

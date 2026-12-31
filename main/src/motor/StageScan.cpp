#include "StageScan.h"
#include "StageScanOrder.h"
#include "Arduino.h"
#include "FocusMotor.h"
#include "Motion.h"
#include "cJsonTool.h"
#include "../canopen/DeviceRouter.h"
#include "../serial/Reply.h"
#include "../serial/SerialProcess.h"
#include <vector>

// -----------------------------------------------------------------------------
// Everything that touches hardware goes through Motion and DeviceRouter, so the
// same code runs on a standalone board (local steppers / PWM lasers / NeoPixels)
// and on a CANopen master whose motors, lasers and LEDs live on slave nodes. The
// camera trigger pin is always local (it is wired to the master / HAT).
//
// Timing model per frame:  move (all changed axes together) -> light on ->
// tPre -> trigger pulse (tTrig) -> [the host triggers] -> tPost -> light off.
// -----------------------------------------------------------------------------
namespace StageScan
{
    static const int kAxes[3] = {Stepper::X, Stepper::Y, Stepper::Z};
    static const char *const kStart[3] = {"xStart", "yStart", "zStart"};
    static const char *const kStep[3] = {"xStep", "yStep", "zStep"};
    static const char *const kCount[3] = {"nX", "nY", "nZ"};
    static const char *const kCoordinate[3] = {"x", "y", "z"};

    struct Place
    {
        int32_t at[3] = {0, 0, 0};
        bool moves[3] = {false, false, false}; // false: this axis stays where it is
    };

    struct Scan
    {
        Place start;
        int32_t step[3] = {0, 0, 0};
        uint16_t n[3] = {1, 1, 1};
        bool zicZac = true;
        bool nonstop = false;
        std::vector<Place> coordinates; // instead of the grid
        int speed = 0;
        int acceleration = 0;
        int preMs = 0;     // settle after the move / light on
        int triggerMs = 1; // camera trigger pulse width
        int postMs = 0;    // exposure after the trigger
        int lasers[StageScanOrder::kLaserChannels] = {0, 0, 0, 0, 0};
        int led = 0;
        bool hostTrigger = false; // tPost begins when the host has triggered the camera
        uint32_t frames = 0; // triggered so far
        char message[160] = ""; // why it could not go on
    };

    static const uint32_t kHostMs = 5000;         // so long the light stays on for a host that does not trigger
    static volatile int32_t s_hostTriggered = -1; // the frame that the host triggered last
    static volatile bool s_paused = false;        // the scan waits before its next move

    // A Stop ends it early
    static void pause(int ms)
    {
        const uint32_t t0 = millis();
        while (!Motion::scanStopped() && (int32_t)(millis() - t0) < ms)
            vTaskDelay(1);
    }

    // -------------------------------------------------------------------------
    // Camera trigger: a clean pulse on CAMERA_TRIGGER_PIN, then the
    // event "cam" with its frame number, for frame counting. Without a trigger pin
    // only the event is sent. With "hostTrigger" the host triggers the camera on that
    // event, now and then some 100 ms late, so the scan waits for its word.
    // False: it did not come, s.message says so.
    // -------------------------------------------------------------------------
    static bool fireTrigger(Scan &s)
    {
        const int pin = pinConfig.CAMERA_TRIGGER_PIN;
        if (pin >= 0)
        {
            const bool inv = pinConfig.CAMERA_TRIGGER_INVERTED;
            digitalWrite(pin, inv ? LOW : HIGH);
            if (s.triggerMs <= 1)
                ets_delay_us(1000); // 1 ms floor keeps opto-isolated inputs happy
            else
                vTaskDelay(pdMS_TO_TICKS(s.triggerMs));
            digitalWrite(pin, inv ? HIGH : LOW);
        }
        const int32_t frame = (int32_t)s.frames++;
        cJSON *cam = cJSON_CreateObject();
        cJSON_AddNumberToObject(cam, "frame", frame);
        SerialProcess::event("cam", cam);
        if (!s.hostTrigger) return true;
        const uint32_t t0 = millis();
        while (s_hostTriggered != frame && !Motion::scanStopped())
        {
            if (millis() - t0 > kHostMs)
            {
                snprintf(s.message, sizeof(s.message), "the host did not trigger the camera for frame %d", (int)frame);
                return false;
            }
            vTaskDelay(1);
        }
        return true;
    }

    // -------------------------------------------------------------------------
    // Lights. LaserController::setLaserVal / LedController::execLedCommand only
    // drive LOCAL hardware; on a CAN master the lasers and the LED array are
    // slave nodes, which only DeviceRouter knows how to reach.
    // False: the light did not switch, s.message says why.
    // -------------------------------------------------------------------------
    static bool switched(Scan &s, cJSON *request, cJSON *reply)
    {
        const bool good = reply != nullptr && !Reply::refused(reply);
        if (!good && s.message[0] == '\0')
            strlcpy(s.message, reply ? cJSON_GetStringValue(cJSON_GetObjectItem(reply, "message")) : "this image cannot switch the light",
                    sizeof(s.message));
        cJSON_Delete(request);
        cJSON_Delete(reply);
        return good;
    }

    static bool setLaser(Scan &s, int channel, int value)
    {
        cJSON *doc = cJSON_CreateObject();
        cJSON_AddNumberToObject(doc, "LASERid", channel);
        cJSON_AddNumberToObject(doc, "LASERval", value);
        return switched(s, doc, DeviceRouter::handleLaserAct(doc));
    }

    static bool setLedArray(Scan &s, int intensity)
    {
        cJSON *doc = cJSON_CreateObject();
        cJSON *led = cJSON_AddObjectToObject(doc, "led");
        if (intensity > 0)
        {
            const int v = intensity > 255 ? 255 : intensity;
            cJSON_AddStringToObject(led, "action", "fill");
            cJSON_AddNumberToObject(led, "r", v);
            cJSON_AddNumberToObject(led, "g", v);
            cJSON_AddNumberToObject(led, "b", v);
        }
        else
        {
            cJSON_AddStringToObject(led, "action", "off");
        }
        return switched(s, doc, DeviceRouter::handleLedAct(doc));
    }

    static bool setChannel(Scan &s, int channel, bool on)
    {
        if (channel == StageScanOrder::kChannelNone) return true;
        if (channel == StageScanOrder::kChannelLed) return setLedArray(s, on ? s.led : 0);
        return setLaser(s, channel, on ? s.lasers[channel] : 0);
    }

    static bool allLightsOff(Scan &s)
    {
        bool off = s.led <= 0 || setLedArray(s, 0);
        for (int j = 0; j < StageScanOrder::kLaserChannels; ++j)
            if (s.lasers[j] > 0) off = setLaser(s, j, 0) && off;
        return off;
    }

    // -------------------------------------------------------------------------
    // Motion: every axis of a place starts together. Axes that stand there
    // already get no command.
    // -------------------------------------------------------------------------
    static MotionEnd startMove(const Scan &s, const Place &to, int &handle)
    {
        Motion::AxisCommand commands[3];
        int count = 0;
        for (int a = 0; a < 3; ++a)
        {
            if (!to.moves[a] || Motion::standsAt(kAxes[a], to.at[a])) continue;
            MotorCommand &c = commands[count].motor;
            commands[count++].axis = kAxes[a];
            c.kind = MotorCommand::Move;
            c.target = to.at[a];
            c.speed = s.speed;
            c.acceleration = s.acceleration;
        }
        return count ? Motion::scanMove(commands, count, handle) : MotionEnd::Reached;
    }

    static MotionEnd moveTo(const Scan &s, const Place &to)
    {
        while (s_paused && !Motion::scanStopped())
            vTaskDelay(1);
        int handle;
        const MotionEnd end = startMove(s, to, handle);
        return end == MotionEnd::Open ? Motion::wait(handle) : end;
    }

    // Trapezoidal profile estimate in ms, for the nonstop trigger schedule.
    static uint32_t travelTimeMs(int32_t from, int32_t to, int32_t speed, int32_t accel)
    {
        const int32_t distance = (to > from) ? (to - from) : (from - to);
        if (distance == 0 || speed <= 0 || accel <= 0) return 0;
        const float accelTime = (float)speed / (float)accel;                 // s
        const float accelDist = (float)speed * (float)speed / (2.0f * accel); // steps
        float total;
        if ((float)distance < 2.0f * accelDist)
        {
            const float peak = sqrtf((float)distance * (float)accel);
            total = 2.0f * peak / (float)accel;
        }
        else
        {
            total = 2.0f * accelTime + ((float)distance - 2.0f * accelDist) / (float)speed;
        }
        return (uint32_t)(total * 1000.0f);
    }

    // -------------------------------------------------------------------------
    // One frame: light on -> tPre -> trigger -> tPost -> light off
    // False: a light did not switch or the host did not trigger, s.message says which.
    // -------------------------------------------------------------------------
    static bool exposeFrame(Scan &s, int channel)
    {
        bool good = setChannel(s, channel, true);
        if (good) pause(s.preMs);
        if (good && !Motion::scanStopped()) good = fireTrigger(s);
        if (good) pause(s.postMs);
        return setChannel(s, channel, false) && good;
    }

    // The trigger of a sweep, dueMs after its start at t0
    static void triggerAt(Scan &s, uint32_t t0, uint32_t dueMs)
    {
        pause((int)dueMs - (int)(millis() - t0));
        pause(s.preMs);
        if (!Motion::scanStopped()) fireTrigger(s);
        pause(s.postMs);
    }

    // -------------------------------------------------------------------------
    // Grid, stop-and-go: the frame order is StageScanOrder::forEachFrame.
    // -------------------------------------------------------------------------
    static MotionEnd gridStopAndGo(Scan &s)
    {
        MotionEnd end = MotionEnd::Reached;
        int last[3] = {-1, -1, -1};
        StageScanOrder::forEachFrame(
            s.n[0], s.n[1], s.n[2], s.zicZac, s.lasers, s.led,
            [&](uint16_t col, uint16_t row, uint16_t iz, int channel) -> bool
            {
                const int index[3] = {col, row, iz};
                Place to = s.start;
                for (int a = 0; a < 3; ++a)
                {
                    to.at[a] += index[a] * s.step[a];
                    to.moves[a] = to.moves[a] && index[a] != last[a];
                    last[a] = index[a];
                }
                end = moveTo(s, to);
                if (end != MotionEnd::Reached || Motion::scanStopped()) return false;
                if (!exposeFrame(s, channel)) end = MotionEnd::Error;
                return end == MotionEnd::Reached;
            });
        return end;
    }

    // -------------------------------------------------------------------------
    // Grid, nonstop: each row is swept continuously and the trigger fires when
    // the motion profile says a column is passed. No light switching and no Z
    // stack; nZ is ignored here.
    // -------------------------------------------------------------------------
    static MotionEnd gridNonstop(Scan &s)
    {
        const int32_t x0 = s.start.at[0];
        for (uint16_t iy = 0; iy < s.n[1]; ++iy)
        {
            const int32_t first = x0 + (int32_t)StageScanOrder::columnFor(0, iy, s.n[0], s.zicZac) * s.step[0];
            const int32_t last = x0 + (int32_t)StageScanOrder::columnFor(s.n[0] - 1, iy, s.n[0], s.zicZac) * s.step[0];
            Place row = s.start;
            row.at[0] = first;
            row.at[1] += (int32_t)iy * s.step[1];
            MotionEnd end = moveTo(s, row);
            if (end != MotionEnd::Reached) return end;

            int handle;
            row.at[0] = last;
            end = startMove(s, row, handle);
            const uint32_t t0 = millis();
            for (uint16_t ix = 0; ix < s.n[0] && (end == MotionEnd::Open || end == MotionEnd::Reached); ++ix)
            {
                if (Motion::scanStopped()) return MotionEnd::Stopped;
                const int32_t x = x0 + (int32_t)StageScanOrder::columnFor(ix, iy, s.n[0], s.zicZac) * s.step[0];
                triggerAt(s, t0, travelTimeMs(first, x, s.speed, s.acceleration));
            }
            if (end == MotionEnd::Open) end = Motion::wait(handle);
            if (end != MotionEnd::Reached) return end;
        }
        return MotionEnd::Reached;
    }

    // -------------------------------------------------------------------------
    // Coordinate list, stop-and-go: move, then one frame per light channel.
    // -------------------------------------------------------------------------
    static MotionEnd coordinatesStopAndGo(Scan &s)
    {
        int seq[StageScanOrder::kLaserChannels + 1];
        const int nCh = StageScanOrder::channelSequence(s.lasers, s.led, seq);
        for (const Place &place : s.coordinates)
        {
            const MotionEnd end = moveTo(s, place);
            if (end != MotionEnd::Reached) return end;
            for (int c = 0; c < nCh; ++c)
            {
                if (Motion::scanStopped()) return MotionEnd::Stopped;
                if (!exposeFrame(s, seq[c])) return MotionEnd::Error;
            }
        }
        return MotionEnd::Reached;
    }

    // -------------------------------------------------------------------------
    // Coordinate list, nonstop: head for the last coordinate and trigger when
    // the motion profile says each intermediate one is passed.
    // -------------------------------------------------------------------------
    static MotionEnd coordinatesNonstop(Scan &s)
    {
        int32_t from[2] = {0, 0};
        for (int a = 0; a < 2; ++a) Motion::position(kAxes[a], from[a]);
        Place last = s.coordinates.back();
        last.moves[2] = false;
        int handle;
        const MotionEnd end = startMove(s, last, handle);
        const uint32_t t0 = millis();
        if (end != MotionEnd::Open && end != MotionEnd::Reached) return end;
        for (const Place &place : s.coordinates)
        {
            if (Motion::scanStopped()) return MotionEnd::Stopped;
            const uint32_t tx = travelTimeMs(from[0], place.at[0], s.speed, s.acceleration);
            const uint32_t ty = travelTimeMs(from[1], place.at[1], s.speed, s.acceleration);
            triggerAt(s, t0, tx > ty ? tx : ty);
        }
        return end == MotionEnd::Open ? Motion::wait(handle) : end;
    }

    static void scanTask(void *arg)
    {
        Scan *s = (Scan *)arg;
        FocusMotor::setEnable(true);
        if (pinConfig.CAMERA_TRIGGER_PIN >= 0)
        {
            pinMode(pinConfig.CAMERA_TRIGGER_PIN, OUTPUT);
            digitalWrite(pinConfig.CAMERA_TRIGGER_PIN, pinConfig.CAMERA_TRIGGER_INVERTED ? HIGH : LOW);
        }
        else
        {
            log_w("stagescan: no CAMERA_TRIGGER_PIN, only events \"cam\" will be sent");
        }
        const bool lights = allLightsOff(*s); // finds one that does not answer before anything moves
        log_i("stagescan: %u coordinates or grid %ux%ux%u from X:%d Y:%d Z:%d step X:%d Y:%d Z:%d nonstop=%d",
              (unsigned)s->coordinates.size(), (unsigned)s->n[0], (unsigned)s->n[1], (unsigned)s->n[2],
              (int)s->start.at[0], (int)s->start.at[1], (int)s->start.at[2],
              (int)s->step[0], (int)s->step[1], (int)s->step[2], (int)s->nonstop);

        const bool grid = s->coordinates.empty();
        const MotionEnd end = !lights ? MotionEnd::Error
                              : grid ? (s->nonstop ? gridNonstop(*s) : gridStopAndGo(*s))
                                     : (s->nonstop ? coordinatesNonstop(*s) : coordinatesStopAndGo(*s));
        allLightsOff(*s); // also covers a stop during an exposure

        cJSON *fields = cJSON_CreateObject();
        cJSON_AddNumberToObject(fields, "frames", s->frames);
        if (s->message[0]) cJSON_AddStringToObject(fields, "message", s->message);
        delete s;
        Motion::scanEnd(Motion::scanStopped() ? MotionEnd::Stopped : end, fields);
        vTaskDelete(NULL);
    }

    // Returns the refusal, or nullptr
    static cJSON *read(cJSON *o, Scan &s, uint16_t &axes)
    {
        cJSON *item = nullptr;
        cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(o, "coordinates"))
        {
            Place place;
            for (int a = 0; a < 3; ++a)
            {
                place.moves[a] = cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(item, kCoordinate[a]));
                place.at[a] = cJsonTool::getJsonInt(item, kCoordinate[a]);
                axes |= place.moves[a] ? 1 << kAxes[a] : 0;
            }
            if (!place.moves[0] || !place.moves[1])
                return Reply::refuse(Reply::BAD_REQUEST, "a coordinate needs an \"x\" and a \"y\"");
            s.coordinates.push_back(place);
        }
        for (int a = 0; a < 3 && s.coordinates.empty(); ++a)
        {
            s.start.at[a] = cJsonTool::getJsonInt(o, kStart[a]);
            s.step[a] = cJsonTool::getJsonInt(o, kStep[a]);
            s.n[a] = (uint16_t)constrain(cJsonTool::getJsonInt(o, kCount[a], 1), 1, 65535);
            s.start.moves[a] = s.n[a] > 1 || cJSON_HasObjectItem(o, kStart[a]);
            axes |= s.start.moves[a] ? 1 << kAxes[a] : 0;
        }
        for (int i = 0; i < StageScanOrder::kLaserChannels; ++i)
        {
            cJSON *value = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(o, "illumination"), i);
            s.lasers[i] = cJSON_IsNumber(value) ? value->valueint : 0;
        }
        s.led = cJsonTool::getJsonInt(o, "led");
        s.zicZac = cJsonTool::getJsonBool(o, "zicZac", true);
        s.nonstop = cJsonTool::getJsonBool(o, "nonstop");
        s.hostTrigger = cJsonTool::getJsonBool(o, "hostTrigger");
        s.preMs = cJsonTool::getJsonInt(o, "tPre");
        s.triggerMs = cJsonTool::getJsonInt(o, "tTrig", 1);
        s.postMs = cJsonTool::getJsonInt(o, "tPost");
        s.speed = cJsonTool::getJsonInt(o, "speed", 20000);
        s.acceleration = cJsonTool::getJsonInt(o, "acceleration", 1000000);
        if (s.speed <= 0 || s.acceleration <= 0)
            return Reply::refuse(Reply::BAD_REQUEST, "\"speed\" and \"acceleration\" of a scan are above 0");
        if (s.nonstop && s.hostTrigger)
            return Reply::refuse(Reply::BAD_REQUEST, "\"nonstop\" cannot wait for \"hostTrigger\"");
        return nullptr;
    }

    cJSON *act(cJSON *settings, int qid)
    {
        if (cJsonTool::getJsonBool(settings, "stopped"))
            return Motion::scanStop();
        if (cJSON_HasObjectItem(settings, "paused"))
        {
            s_paused = cJsonTool::getJsonBool(settings, "paused");
            return Reply::ok();
        }
        if (cJSON_HasObjectItem(settings, "triggered"))
        {
            s_hostTriggered = cJsonTool::getJsonInt(settings, "triggered");
            return Reply::ok();
        }
        Scan *s = new Scan();
        uint16_t axes = 0;
        cJSON *refusal = read(settings, *s, axes);
        if (refusal == nullptr)
            refusal = Motion::scanStart(qid, axes);
        if (refusal == nullptr)
        {
            s_hostTriggered = -1;
            s_paused = false;
            for (int a = 0; a < 3; ++a)
                if (!cJSON_HasObjectItem(settings, kStart[a]))
                    Motion::position(kAxes[a], s->start.at[a]);
            // Priority 1 (not 0): the scan must not share the idle priority with
            // everything else that yields, or its ms delays stretch unpredictably.
            if (xTaskCreate(scanTask, "stageScan", pinConfig.STAGESCAN_TASK_STACKSIZE, s, 1, NULL) == pdPASS)
                return Reply::ok();
            Motion::scanCancel();
            refusal = Reply::refuse(Reply::BUSY, "no memory for the scan");
        }
        delete s;
        return refusal;
    }
}

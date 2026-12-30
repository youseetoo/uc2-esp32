#include "Motion.h"
#include "Arduino.h"
#include "cJsonTool.h"
#include "FocusMotor.h"
#include "MotionRequests.h"
#include "MotorJsonParser.h"
#include "../serial/Protocol.h"
#include "../serial/Reply.h"
#include "../serial/SerialProcess.h"
#ifdef CAN_CONTROLLER_CANOPEN
#include "../canopen/CANopenModule.h"
#include "../canopen/UC2_OD_Indices.h"
#endif
#ifdef DIGITAL_IN_CONTROLLER
#include "../digitalin/DigitalInController.h"
#endif
#ifdef AXIS_CONTROLLER
#include "../axis/AxisController.h"
#endif
#ifdef STAGE_SCAN
#include "StageScan.h"
#include "StrobeSweep.h"
#endif

namespace Motion
{
    typedef UC2::RouteEntry Route;

    static_assert(MOTOR_AXIS_COUNT <= MotionRequests::AXES, "MotionRequests needs a place for every axis");
    static constexpr uint32_t FRESH_MS = 2000; // a board reports at least once a second
    static constexpr uint32_t FIRST_MS = 600;  // wait for the first report after a start
    static constexpr uint32_t TELL_MS = 50;    // between two events with the positions of axes that move
    static constexpr uint32_t STOP_MS = 500;   // until a Stop is confirmed; homing takes up to 0.3 s to end

    struct Lock
    {
        explicit Lock(SemaphoreHandle_t m) : mutex(m) { xSemaphoreTake(mutex, portMAX_DELAY); }
        ~Lock() { xSemaphoreGive(mutex); }
        Lock(const Lock &) = delete;
        SemaphoreHandle_t mutex;
    };
    // Held while a command goes out: over CAN it is several writes. Taken before s_table.
    static SemaphoreHandle_t s_sender = xSemaphoreCreateMutex();
    static SemaphoreHandle_t s_table = xSemaphoreCreateMutex(); // s_requests and s_sentId
    static MotionRequests s_requests;
    static uint8_t s_sentId[MOTOR_AXIS_COUNT] = {0}; // the newest id this board gave each axis

    static volatile bool s_scan = false; // one runs
    static volatile bool s_scanStop = false;
    static volatile bool s_scanReplied = false;
    static int s_scanQid = 0;
    static uint16_t s_scanAxes = 0;
    static char s_scanMessage[160] = ""; // why a move of it did not start
    static volatile bool s_gamepadLocked = false;

    const Route *routeOf(int axis)
    {
        if (axis < 0 || axis >= MOTOR_AXIS_COUNT)
            return nullptr;
        const Route *r = UC2::RoutingTable::find(Route::MOTOR, (uint8_t)axis);
#ifdef CAN_CONTROLLER_CANOPEN
        return r && r->where != Route::OFF ? r : nullptr;
#else
        return r && r->where == Route::LOCAL ? r : nullptr;
#endif
    }

    static LastReport lastReport(const Route &route, int axis)
    {
#ifdef CAN_CONTROLLER_CANOPEN
        if (route.where == Route::REMOTE)
            return CANopenModule::remoteAxis(route.nodeId, route.subAxis);
#endif
        LastReport own;
        own.report = FocusMotor::report(axis);
        own.atMs = millis();
        own.seen = true;
        return own;
    }

    // The same, but nothing from a board with another protocol: it says something else with the same bytes.
    static LastReport understood(const Route &route, int axis)
    {
#ifdef CAN_CONTROLLER_CANOPEN
        if (route.where == Route::REMOTE && CANopenModule::protocolOf(route.nodeId) != UC2_PROTOCOL)
            return LastReport();
#endif
        return lastReport(route, axis);
    }

    static bool fresh(const LastReport &last) { return last.seen && millis() - last.atMs <= FRESH_MS; }

    static cJSON *addAxis(cJSON *steppers, int axis, cJSON *position)
    {
        cJSON *s = cJSON_CreateObject();
        cJSON_AddNumberToObject(s, "stepperid", axis);
        cJSON_AddItemToObject(s, "position", position);
        cJSON_AddItemToArray(steppers, s);
        return s;
    }

    // ---- Refusals -------------------------------------------------------------------

    static bool emergencyStop()
    {
#ifdef DIGITAL_IN_CONTROLLER
        if (DigitalInController::isEmergencyActive())
            return true;
#endif
#ifdef CAN_CONTROLLER_CANOPEN
        if (CANopenModule::remoteEstop())
            return true;
#endif
        return false;
    }

    // Why nothing may start now, whichever axis, or nullptr
    static cJSON *notNow(bool forScan)
    {
        if (emergencyStop())
            return Reply::refuse(Reply::ESTOP, "the emergency stop is pressed");
        if (s_scan && !forScan)
            return Reply::refuse(Reply::BUSY, "a scan is running");
#ifdef CAN_CONTROLLER_CANOPEN
        if (CANopenModule::sdoDownloadActive())
            return Reply::refuse(Reply::BUSY, "a board is being updated");
#endif
        return nullptr;
    }

    // Why this board cannot run the axis now, or nullptr. last: its newest report.
    static cJSON *notThere(const Route &route, int axis, LastReport &last)
    {
        last = lastReport(route, axis);
#ifdef CAN_CONTROLLER_CANOPEN
        if (route.where != Route::REMOTE)
            return nullptr;
        const uint8_t protocol = CANopenModule::protocolOf(route.nodeId);
        if (protocol == 0)
            return Reply::refuse(Reply::UNREACHABLE, "axis %d: node %u does not answer", axis, route.nodeId);
        if (protocol != UC2_PROTOCOL)
            return Reply::refuse(Reply::UNREACHABLE, "axis %d: node %u speaks protocol %u and this board %u; update the node",
                                 axis, route.nodeId, protocol, UC2_PROTOCOL);
        for (const uint32_t t0 = millis(); !fresh(last) && millis() - t0 < FIRST_MS; last = lastReport(route, axis))
            vTaskDelay(pdMS_TO_TICKS(5));
        if (!fresh(last))
            return Reply::refuse(Reply::UNREACHABLE, "axis %d: node %u reports no position", axis, route.nodeId);
#endif
        return nullptr;
    }

    // Why this command cannot run now, or nullptr
    static cJSON *check(const Route &route, int axis, const MotorCommand &c)
    {
        LastReport last;
        if (cJSON *refusal = notThere(route, axis, last))
            return refusal;
        const int64_t way = c.kind == MotorCommand::Jog    ? (int64_t)c.speed
                            : c.kind == MotorCommand::Move ? (int64_t)c.target - last.report.position
                                                           : 0;
        if (way != 0 && last.report.limit == (way > 0 ? 1 : -1))
            return Reply::refuse(Reply::LIMIT, "axis %d stands on the end switch of its %s side",
                                 axis, way > 0 ? "plus" : "minus");
        return nullptr;
    }

    // ---- To the motors --------------------------------------------------------------

    // The values of a command for another board. They do nothing until launch().
    static bool sendValues(const Route &route, const MotorCommand &c)
    {
#ifdef CAN_CONTROLLER_CANOPEN
        if (route.where != Route::REMOTE || c.kind == MotorCommand::Stop)
            return true;
        const uint8_t node = route.nodeId;
        const uint8_t sub = route.subAxis + 1;
        if (c.kind == MotorCommand::Home)
            return CANopenModule::writeSDO_u32(node, UC2_OD::HOMING_SPEED, sub, (uint32_t)c.home.speed) &&
                   CANopenModule::writeSDO_u8(node, UC2_OD::HOMING_DIRECTION, sub, (uint8_t)c.home.direction) &&
                   CANopenModule::writeSDO_u32(node, UC2_OD::HOMING_TIMEOUT, sub, (uint32_t)c.home.timeout) &&
                   CANopenModule::writeSDO_i32(node, UC2_OD::HOMING_ENDSTOP_RELEASE, sub, c.home.offset) &&
                   CANopenModule::writeSDO_u8(node, UC2_OD::HOMING_ENDSTOP_POLARITY, sub, (uint8_t)c.home.polarity);
        const bool jog = c.kind == MotorCommand::Jog;
        return (jog || CANopenModule::writeSDO_i32(node, UC2_OD::MOTOR_TARGET_POSITION, sub, c.target)) &&
               (jog || CANopenModule::writeSDO_u8(node, UC2_OD::MOTOR_IS_ABSOLUTE, sub, c.relative ? 0 : 1)) &&
               CANopenModule::writeSDO_u8(node, UC2_OD::MOTOR_IS_FOREVER, sub, jog ? 1 : 0) &&
               CANopenModule::writeSDO_u32(node, UC2_OD::MOTOR_SPEED, sub, (uint32_t)c.speed) &&
               (c.acceleration <= 0 ||
                CANopenModule::writeSDO_u32(node, UC2_OD::MOTOR_ACCELERATION, sub, (uint32_t)c.acceleration));
#else
        return true;
#endif
    }

    static bool launch(const Route &route, int axis, const MotorCommand &c)
    {
#ifdef CAN_CONTROLLER_CANOPEN
        if (route.where == Route::REMOTE)
        {
            const uint8_t sub = route.subAxis + 1;
            if (c.id != AxisReport::ID_OTHER &&
                !CANopenModule::writeSDO_u8(route.nodeId, UC2_OD::MOTOR_COMMAND_ID, sub, c.id))
                return false;
            if (c.kind == MotorCommand::Home)
                return CANopenModule::writeSDO_u8(route.nodeId, UC2_OD::HOMING_COMMAND, sub, c.home.hard ? 2 : 1);
            const int shift = c.kind == MotorCommand::Stop ? route.subAxis + 4 : route.subAxis;
            return CANopenModule::writeSDO_u8(route.nodeId, UC2_OD::MOTOR_COMMAND_WORD, 0, (uint8_t)(1u << shift));
        }
#endif
        FocusMotor::command(axis, c);
        return true;
    }

    // An id that no report of this axis can carry yet. Under s_table.
    static uint8_t newId(const Route &route, int axis)
    {
        static uint8_t id = AxisReport::ID_LAST;
        const uint8_t reported = lastReport(route, axis).report.commandId;
        do
            id = id == AxisReport::ID_LAST ? AxisReport::ID_FIRST : id + 1;
        while (id == reported || id == s_sentId[axis]);
        s_sentId[axis] = id;
        return id;
    }

    // Returns the id of the Stop, 0 when the board did not take it. Under s_sender.
    static uint8_t sendStop(const Route &route, int axis)
    {
        MotorCommand stop;
        uint8_t before;
        {
            Lock table(s_table);
            stop.id = newId(route, axis);
            before = s_requests.sent(axis, stop.id, millis());
        }
        if (launch(route, axis, stop))
            return stop.id;
        Lock table(s_table);
        s_requests.sent(axis, before, millis());
        return 0;
    }

    // Stops these axes and returns the reply: where they stand.
    static cJSON *stop(uint16_t axes)
    {
        if (s_scan && (axes & s_scanAxes))
            s_scanStop = true;
        const Route *routes[MOTOR_AXIS_COUNT];
        uint8_t ids[MOTOR_AXIS_COUNT] = {0};
        {
            Lock sender(s_sender);
            for (int axis = MOTOR_AXIS_COUNT - 1; axis >= 0; axis--) // Z first, it can hit the sample
            {
                routes[axis] = (axes & bit(axis)) ? routeOf(axis) : nullptr;
                if (routes[axis])
                    ids[axis] = sendStop(*routes[axis], axis);
            }
        }
        cJSON *steppers = cJSON_CreateArray();
        int silent = -1;
        const uint32_t t0 = millis();
        for (int axis = 0; axis < MOTOR_AXIS_COUNT; axis++)
        {
            if (routes[axis] == nullptr)
                continue;
            for (;;)
            {
                const LastReport last = lastReport(*routes[axis], axis);
                if (ids[axis] && last.report.commandId == ids[axis] && last.report.end != MotionEnd::Open)
                {
                    addAxis(steppers, axis, cJSON_CreateNumber(last.report.position));
                    break;
                }
                if (ids[axis] == 0 || millis() - t0 > STOP_MS)
                {
                    silent = axis;
                    break;
                }
                vTaskDelay(1);
            }
        }
        cJSON *body = silent < 0 ? Reply::ok()
                                 : Reply::refuse(Reply::UNREACHABLE, "axis %d did not confirm the stop", silent);
        cJSON_AddItemToObject(body, "steppers", steppers);
        return body;
    }

    // ---- Ends -----------------------------------------------------------------------

    static void sendEnds()
    {
        for (;;)
        {
            MotionRequests::Request r;
            {
                Lock table(s_table);
                if (!s_requests.nextEnded(r))
                    return;
            }
            cJSON *line = cJSON_CreateObject();
            cJSON_AddNumberToObject(line, "qid", r.qid);
            cJSON_AddStringToObject(line, "end", motionEndWord(r.end()));
            cJSON *steppers = cJSON_AddArrayToObject(line, "steppers");
            for (int axis = 0; axis < MOTOR_AXIS_COUNT; axis++)
                if (r.axis[axis].used)
                    cJSON_AddStringToObject(addAxis(steppers, axis, cJSON_CreateNumber(r.axis[axis].position)),
                                            "end", motionEndWord(r.axis[axis].end));
            SerialProcess::send(line);
        }
    }

    static void readReports()
    {
        for (int axis = 0; axis < MOTOR_AXIS_COUNT; axis++)
        {
            const Route *route = routeOf(axis);
            if (route == nullptr)
                continue;
            const LastReport last = lastReport(*route, axis);
            if (!last.seen)
                continue;
            Lock table(s_table);
            s_requests.update(axis, last.report, last.atMs, millis());
        }
    }

    // Where the axes are, for the host: every one that moved since it was told last, whoever moves it, on
    // the way and when it stands. Also the first report after a start.
    static void tellPositions()
    {
        static LastReport told[MOTOR_AXIS_COUNT];
        static uint32_t toldMs = 0;
        if (millis() - toldMs < TELL_MS)
            return;
        toldMs = millis();
        cJSON *steppers = cJSON_CreateArray();
        for (int axis = 0; axis < MOTOR_AXIS_COUNT; axis++)
        {
            const Route *route = routeOf(axis);
            if (route == nullptr)
                continue;
            const LastReport last = understood(*route, axis);
            if (!last.seen || (told[axis].seen && last.report.position == told[axis].report.position &&
                               last.report.moving == told[axis].report.moving))
                continue;
            told[axis] = last;
            cJSON_AddNumberToObject(addAxis(steppers, axis, cJSON_CreateNumber(last.report.position)),
                                    "moving", last.report.moving ? 1 : 0);
        }
        if (cJSON_GetArraySize(steppers) == 0)
        {
            cJSON_Delete(steppers);
            return;
        }
        cJSON *fields = cJSON_CreateObject();
        cJSON_AddItemToObject(fields, "steppers", steppers);
        SerialProcess::event("position", fields);
    }

    void loop()
    {
        readReports();
        sendEnds();
        tellPositions();
    }

    void replied(int qid)
    {
        if (qid <= 0)
            return;
        {
            Lock table(s_table);
            s_requests.replied(qid);
        }
        if (qid == s_scanQid)
            s_scanReplied = true;
    }

    // ---- Requests -------------------------------------------------------------------

    // Starts the commands together. nullptr when they run, else the refusal.
    static cJSON *start(AxisCommand *commands, int count, int qid, int *handle = nullptr)
    {
        const bool forScan = qid == MotionRequests::TASK;
        const Route *routes[MOTOR_AXIS_COUNT];
        uint16_t axes = 0;
        if (cJSON *refusal = notNow(forScan))
            return refusal;
        for (int i = 0; i < count; i++)
        {
            routes[i] = routeOf(commands[i].axis);
            if (routes[i] == nullptr)
                return Reply::refuse(Reply::BAD_REQUEST, "there is no axis %d", commands[i].axis);
            if (cJSON *refusal = check(*routes[i], commands[i].axis, commands[i].motor))
                return refusal;
            axes |= bit(commands[i].axis);
        }
        sendEnds(); // makes room in the table

        Lock sender(s_sender);
        if (forScan && s_scanStop)
            return Reply::refuse(Reply::BUSY, "the scan was stopped");
        for (int i = 0; i < count; i++)
            if (!sendValues(*routes[i], commands[i].motor))
                return Reply::refuse(Reply::UNREACHABLE, "axis %d: node %u did not answer",
                                     commands[i].axis, routes[i]->nodeId);
        // From here on the axes belong to this request
        int request;
        {
            Lock table(s_table);
            if (s_requests.full())
                return Reply::refuse(Reply::BUSY, "too many motions run at once");
            for (int i = 0; i < count; i++)
                s_requests.finish(commands[i].axis, MotionEnd::Replaced,
                                  lastReport(*routes[i], commands[i].axis).report.position);
            request = s_requests.open(qid, axes);
            for (int i = 0; i < count; i++)
            {
                commands[i].motor.id = newId(*routes[i], commands[i].axis);
                s_requests.sent(commands[i].axis, commands[i].motor.id, millis());
            }
        }
        for (int i = 0; i < count; i++)
        {
            if (launch(*routes[i], commands[i].axis, commands[i].motor))
                continue;
            // No answer does not mean that it did not start
            for (int k = 0; k < count; k++)
                sendStop(*routes[k], commands[k].axis);
            Lock table(s_table);
            s_requests.drop(request);
            return Reply::refuse(Reply::UNREACHABLE, "axis %d: node %u did not confirm the command",
                                 commands[i].axis, routes[i]->nodeId);
        }
        if (handle)
            *handle = request;
        return nullptr;
    }

    static cJSON *startForHost(cJSON *request, AxisCommand *commands, int count)
    {
        const int qid = cJsonTool::getJsonInt(request, "qid");
        cJSON *refusal = start(commands, count, qid > 0 ? qid : MotionRequests::NOBODY);
        return refusal ? refusal : Reply::ok();
    }

    // One entry of "steppers" that moves its axis
    static cJSON *readMove(cJSON *s, int axis, const Route &route, MotorCommand &c)
    {
        cJSON *target = cJSON_GetObjectItemCaseSensitive(s, "position");
        cJSON *closedLoop = cJSON_GetObjectItemCaseSensitive(s, "closedloop");
        c.speed = cJsonTool::getJsonInt(s, "speed");
        c.acceleration = abs(cJsonTool::getJsonInt(s, "acceleration"));
        if (cJsonTool::getJsonBool(s, "isforever"))
        {
            c.kind = MotorCommand::Jog;
            if (c.speed == 0)
                return Reply::refuse(Reply::BAD_REQUEST, "axis %d: a jog needs a \"speed\", its sign is the direction", axis);
            return nullptr;
        }
        c.kind = MotorCommand::Move;
        if (!cJSON_IsNumber(target) || c.speed <= 0)
            return Reply::refuse(Reply::BAD_REQUEST, "axis %d: a move needs a \"position\" and a \"speed\" above 0", axis);
        if (!cJsonTool::getJsonBool(s, "isabs", true))
            return Reply::refuse(Reply::BAD_REQUEST, "axis %d: a \"position\" is always absolute", axis);
        c.target = target->valueint;
        if (closedLoop == nullptr)
            return nullptr;
#ifdef AXIS_CONTROLLER
        // For this move only: 0 to 3 as "axismode", true = 2
        const int mode = cJSON_IsBool(closedLoop) ? (cJSON_IsTrue(closedLoop) ? MODE_CORRECT : MODE_OPEN_LOOP)
                                                  : closedLoop->valueint;
        if (route.where == Route::LOCAL && mode >= MODE_OPEN_LOOP && mode <= MODE_SERVO)
        {
            c.closedLoop = (uint8_t)mode;
            return nullptr;
        }
#endif
        return Reply::refuse(Reply::BAD_REQUEST, "axis %d: \"closedloop\" is 0 to 3, on the USB port of the motor board", axis);
    }

    // {"task":"/motor_act","qid":5,"motor":{"steppers":[{"stepperid":1,"position":1000,"speed":20000,"acceleration":100000}]}}
    // {"task":"/motor_act","qid":6,"motor":{"steppers":[{"stepperid":1,"isforever":1,"speed":-2000}]}}
    // {"task":"/motor_act","qid":7,"motor":{"steppers":[{"stepperid":1,"isStop":1},{"stepperid":2,"isStop":1}]}}
    cJSON *act(cJSON *request)
    {
        bool done = false; // something of the request was a setting
        if (cJSON *refusal = MotorJsonParser::settings(request, done))
            return refusal;
#ifdef STAGE_SCAN
        const int qid = cJsonTool::getJsonInt(request, "qid");
        if (cJSON *scan = cJSON_GetObjectItemCaseSensitive(request, "stagescan"))
            return StageScan::act(scan, qid);
        if (cJSON *sweep = cJSON_GetObjectItemCaseSensitive(request, "strobesweep"))
            return StrobeSweep::act(sweep, qid);
#endif
        AxisCommand commands[MOTOR_AXIS_COUNT];
        int count = 0;
        uint16_t used = 0, stops = 0;
        cJSON *s = nullptr;
        cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(request, "motor"), "steppers"))
        {
            const int axis = cJsonTool::getJsonInt(s, "stepperid", -1);
            const bool isStop = cJsonTool::getJsonBool(s, "isStop");
            const Route *route = routeOf(axis);
            if (route == nullptr && isStop)
                continue; // it stands
            if (route == nullptr)
                return Reply::refuse(Reply::BAD_REQUEST, "there is no axis %d", axis);
            if (used & bit(axis))
                return Reply::refuse(Reply::BAD_REQUEST, "axis %d is in the request twice", axis);
            used |= bit(axis);
            if (isStop)
            {
                stops |= bit(axis);
                continue;
            }
            bool setting = false;
            if (cJSON *refusal = MotorJsonParser::closedLoop(s, axis, *route, setting))
                return refusal;
            if (setting)
            {
                done = true;
                if (!cJSON_HasObjectItem(s, "position") && !cJSON_HasObjectItem(s, "isforever"))
                    continue;
            }
            commands[count].axis = axis;
            if (cJSON *refusal = readMove(s, axis, *route, commands[count].motor))
                return refusal;
            count++;
        }
        if (stops && count)
            return Reply::refuse(Reply::BAD_REQUEST, "a stop and a move in one request");
        if (stops)
            return stop(stops);
        if (count)
            return startForHost(request, commands, count);
        return done ? Reply::ok() : Reply::refuse(Reply::BAD_REQUEST, "nothing to do for a motor in this request");
    }

    // {"task":"/home_act","qid":8,"home":{"steppers":[{"stepperid":1,"speed":20000,"direction":-1,"timeout":20000,
    //   "endstoppolarity":1,"endoffset":0,"hardhome":0}]}}
    cJSON *home(cJSON *request)
    {
        AxisCommand commands[MOTOR_AXIS_COUNT];
        int count = 0;
        uint16_t used = 0;
        cJSON *s = nullptr;
        cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(request, "home"), "steppers"))
        {
            const int axis = cJsonTool::getJsonInt(s, "stepperid", -1);
            const int direction = cJsonTool::getJsonInt(s, "direction");
            if (routeOf(axis) == nullptr)
                return Reply::refuse(Reply::BAD_REQUEST, "there is no axis %d", axis);
            if (used & bit(axis))
                return Reply::refuse(Reply::BAD_REQUEST, "axis %d is in the request twice", axis);
            used |= bit(axis);
            MotorCommand &c = commands[count].motor;
            commands[count++].axis = axis;
            c.kind = MotorCommand::Home;
            c.home.speed = abs(cJsonTool::getJsonInt(s, "speed"));
            c.home.direction = direction < 0 ? -1 : 1;
            c.home.timeout = cJsonTool::getJsonInt(s, "timeout", 20000);
            c.home.polarity = (int8_t)cJsonTool::getJsonInt(s, "endstoppolarity", -1);
            c.home.offset = cJsonTool::getJsonInt(s, "endoffset");
            c.home.hard = cJsonTool::getJsonBool(s, "hardhome");
            if (c.home.speed == 0 || direction == 0 || c.home.timeout <= 0)
                return Reply::refuse(Reply::BAD_REQUEST, "axis %d: homing needs a \"speed\", a \"direction\" and a \"timeout\" in ms", axis);
            if (c.home.offsetIntoSwitch())
                return Reply::refuse(Reply::BAD_REQUEST, "axis %d: \"endoffset\" would drive it back into its home switch", axis);
        }
        if (count == 0)
            return Reply::refuse(Reply::BAD_REQUEST, "no axis to home");
        return startForHost(request, commands, count);
    }

    cJSON *get()
    {
        cJSON *body = Reply::ok();
        cJSON_AddNumberToObject(body, "scan", s_scan ? 1 : 0);
        cJSON *steppers = cJSON_AddArrayToObject(body, "steppers");
        for (int axis = 0; axis < MOTOR_AXIS_COUNT; axis++)
        {
            const Route *route = routeOf(axis);
            if (route == nullptr)
                continue;
            bool open; // read first: once it is over, the report below is the one that says so
            {
                Lock table(s_table);
                open = s_requests.isOpen(axis);
            }
            const LastReport last = understood(*route, axis);
            cJSON *s = addAxis(steppers, axis, last.seen ? cJSON_CreateNumber(last.report.position) : cJSON_CreateNull());
            cJSON_AddNumberToObject(s, "moving", last.report.moving || open ? 1 : 0);
            cJSON_AddNumberToObject(s, "homed", last.report.homed ? 1 : 0);
            cJSON_AddNumberToObject(s, "limit", last.report.limit);
            cJSON_AddNumberToObject(s, "fresh", fresh(last) ? 1 : 0);
#ifdef AXIS_CONTROLLER
            if (route->where == Route::LOCAL)
            {
                const AxisFeedback f = AxisController::getFeedback(axis);
                cJSON_AddNumberToObject(s, "measured", f.measuredSteps);
                cJSON_AddNumberToObject(s, "posErr", f.positionErrorSteps);
                cJSON_AddNumberToObject(s, "axismode", f.mode);
                cJSON_AddNumberToObject(s, "health", f.health);
                cJSON_AddNumberToObject(s, "fault", f.fault);
                cJSON_AddNumberToObject(s, "calibrated", f.calibrated ? 1 : 0);
                cJSON_AddNumberToObject(s, "rawCounts", (double)f.rawCounts);
            }
#endif
        }
        return body;
    }

    // ---- Gamepad --------------------------------------------------------------------

    void lockGamepad(bool locked) { s_gamepadLocked = locked; }

    static bool hostMoves(int axis)
    {
        Lock table(s_table);
        return s_requests.isOpen(axis);
    }

    bool hostHas(int axis) { return s_gamepadLocked || s_scan || hostMoves(axis); }

    bool drive(int axis, const MotorCommand &c)
    {
        const Route *route = routeOf(axis);
        if (route == nullptr)
            return true;
        Lock sender(s_sender); // so that no command of the host starts in between
        // What the gamepad drove on an axis ended when the host moved it: its Stop comes too late
        if (c.kind == MotorCommand::Stop ? hostMoves(axis) : hostHas(axis) || emergencyStop())
            return true;
        return sendValues(*route, c) && launch(*route, axis, c);
    }

    bool position(int axis, int32_t &steps)
    {
        const Route *route = routeOf(axis);
        const LastReport last = route ? lastReport(*route, axis) : LastReport();
        if (last.seen)
            steps = last.report.position;
        return last.seen;
    }

    bool standsAt(int axis, int32_t steps)
    {
        const Route *route = routeOf(axis);
        if (route == nullptr)
            return false;
        const LastReport last = lastReport(*route, axis);
        Lock table(s_table);
        return last.report.standsAt(steps, s_sentId[axis]);
    }

    // ---- Scans ----------------------------------------------------------------------

    cJSON *scanStart(int qid, uint16_t axes)
    {
        if (cJSON *refusal = notNow(false))
            return refusal;
        for (int axis = 0; axis < MotionRequests::AXES; axis++)
        {
            if (!(axes & bit(axis)))
                continue;
            const Route *route = routeOf(axis);
            if (route == nullptr)
                return Reply::refuse(Reply::BAD_REQUEST, "there is no axis %d", axis);
            LastReport last;
            if (cJSON *refusal = notThere(*route, axis, last))
                return refusal;
        }
        s_scanQid = qid;
        s_scanAxes = axes;
        s_scanMessage[0] = '\0';
        s_scanStop = false;
        s_scanReplied = qid <= 0;
        s_scan = true;
        return nullptr;
    }

    void scanCancel() { s_scan = false; }
    bool scanStopped() { return s_scanStop; }

    cJSON *scanStop()
    {
        if (!s_scan)
            return Reply::ok();
        s_scanStop = true;
        return stop(s_scanAxes);
    }

    MotionEnd scanMove(const AxisCommand *commands, int count, int &handle)
    {
        AxisCommand own[MOTOR_AXIS_COUNT];
        for (int i = 0; i < count; i++)
            own[i] = commands[i];
        cJSON *refusal = start(own, count, MotionRequests::TASK, &handle);
        if (refusal == nullptr)
            return MotionEnd::Open;
        const bool limit = !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(refusal, "error")), Reply::LIMIT);
        if (!s_scanStop)
            strlcpy(s_scanMessage, cJSON_GetStringValue(cJSON_GetObjectItem(refusal, "message")), sizeof(s_scanMessage));
        cJSON_Delete(refusal);
        return s_scanStop ? MotionEnd::Stopped : limit ? MotionEnd::Limit : MotionEnd::Error;
    }

    MotionEnd ended(int handle)
    {
        readReports();
        Lock table(s_table);
        return s_requests.take(handle);
    }

    MotionEnd wait(int handle)
    {
        MotionEnd end;
        while ((end = ended(handle)) == MotionEnd::Open)
            vTaskDelay(1);
        return end;
    }

    void scanEnd(MotionEnd end, cJSON *fields)
    {
        if (end != MotionEnd::Reached)
            cJSON_Delete(stop(s_scanAxes));
        {
            Lock table(s_table);
            s_requests.dropTasks();
        }
        cJSON_AddNumberToObject(fields, "qid", s_scanQid);
        cJSON_AddStringToObject(fields, "end", motionEndWord(end));
        if (s_scanMessage[0] && !cJSON_HasObjectItem(fields, "message"))
            cJSON_AddStringToObject(fields, "message", s_scanMessage);
        cJSON *steppers = cJSON_AddArrayToObject(fields, "steppers");
        for (int axis = 0; axis < MOTOR_AXIS_COUNT; axis++)
        {
            int32_t steps = 0;
            if ((s_scanAxes & bit(axis)) && position(axis, steps))
                addAxis(steppers, axis, cJSON_CreateNumber(steps));
        }
        while (!s_scanReplied)
            vTaskDelay(1);
        const bool wanted = s_scanQid > 0;
        s_scan = false; // before the end: the host may start the next one on it
        if (wanted)
            SerialProcess::send(fields);
        else
            cJSON_Delete(fields);
    }
}

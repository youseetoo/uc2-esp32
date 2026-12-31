#pragma once
#include <PinConfig.h>
#include "cJSON.h"
#include "MotionReport.h"
#include "MotorTypes.h"
#include "../canopen/RoutingTable.h"

// Every motion starts and ends here, on this board and on the motor boards of its CAN
// bus: the requests of the host, the scans and the gamepad. What the host sends and
// gets: DOCS/SERIAL_PROTOCOL.md.
namespace Motion
{
    // /motor_act, /motor_get and /home_act. They return the body of the reply (serial/Reply.h).
    cJSON *act(cJSON *request);
    cJSON *get();
    cJSON *home(cJSON *request);
    // The reply to this request is on its way to the host: now its end may follow.
    void replied(int qid);
    // Compares what runs with the reports of the axes and sends the ends. Main loop.
    void loop();

    // The gamepad: no reply and no end. It moves no axis that the host has, and none while the
    // emergency stop is pressed. False when the board of that axis did not take the command.
    bool drive(int axis, const MotorCommand &c);
    // The host moves this axis. During a scan and with lockGamepad() it has all of them.
    bool hostHas(int axis);
    void lockGamepad(bool locked);

    // Where the motor of an axis is, nullptr when there is no such axis.
    const UC2::RouteEntry *routeOf(int axis);
    // Where an axis was last reported. False before its first report.
    bool position(int axis, int32_t &steps);
    // The axis has come to rest there. False also while its board has not reported it yet.
    bool standsAt(int axis, int32_t steps);

    // ---- Scans ----------------------------------------------------------------------
    // One at a time, each in a task of its own. While one runs, the host can start
    // nothing else, and a Stop for one of its axes stops the scan.
    struct AxisCommand
    {
        int axis;
        MotorCommand motor;
    };
    // For the request that starts a scan which moves these axes (one bit each):
    // nullptr when it may run, else the refusal.
    cJSON *scanStart(int qid, uint16_t axes);
    void scanCancel();   // it does not run after all
    cJSON *scanStop();   // for the request that stops it
    bool scanStopped();  // somebody has stopped it
    // Starts a move: Open, or why it did not start.
    MotionEnd scanMove(const AxisCommand *commands, int count, int &handle);
    MotionEnd ended(int handle); // Open while it runs. Any other answer comes only once.
    MotionEnd wait(int handle);
    // The scan is over. Stops its axes unless they got where they should, and sends the
    // end with these fields. Takes the fields over.
    void scanEnd(MotionEnd end, cJSON *fields);
}

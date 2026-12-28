#pragma once
#include "cJSON.h"
#include "../canopen/RoutingTable.h"

// What /motor_act sets, apart from motions (Motion.cpp). Both return the refusal, or
// nullptr, and set done when there was something of theirs in the request.
namespace MotorJsonParser
{
    // "isen", "isenauto", "setpos", "setdir", "hardlimits", "joystickdir", "speedmult"
    cJSON *settings(cJSON *request, bool &done);
    // The closed loop of one axis, in its entry of "steppers": "calibrate", "axismode",
    // "axisreset", "encmonitor", "enctable"
    cJSON *closedLoop(cJSON *stepper, int axis, const UC2::RouteEntry &route, bool &done);
}

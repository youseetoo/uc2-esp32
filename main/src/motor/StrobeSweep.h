#pragma once
// Strobed constant-velocity sweep (master / standalone board).
//
// {"task":"/motor_act","qid":5,"strobesweep":{"axis":1,"target":250000,"speed":20000,
//   "periodUs":33333,"trigUs":100,"laser":4,"delayUs":1200,"widthUs":20,
//   "latch":1,"report":16,"maxFrames":0}}
// {"task":"/motor_act","qid":6,"strobesweep":{"stopped":1}}
//
// Per frame the camera trigger pulses and, when a laser is given, the flash
// fires delayUs later for widthUs. If the flash or the position comes from a
// CAN node, the frame is a SYNC frame: the camera pulses when the SYNC has
// left the controller, the illumination node flashes relative to its SYNC
// reception and the motor node latches its position (TPDO3). Otherwise the
// sweep task fires everything locally.
//
// Reports while running: {"event":"sweep","n":[1,2,...],"x":[steps,...]}
// The end carries "frames", "camera" (pulses), "flashes" (-1: not known),
//   "positions", "latch":0|1, "strobe":0|1
#include "cJSON.h"

namespace StrobeSweep
{
    cJSON *act(cJSON *settings, int qid); // the "strobesweep" of /motor_act; returns the body of the reply
}

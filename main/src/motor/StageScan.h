#pragma once
#include "cJSON.h"

// Hardware-triggered stage scan: the firmware walks a grid (or a coordinate
// list), switches the lights and fires the camera trigger; the host only
// collects frames. The frame order is defined in StageScanOrder.h and mirrored
// by ImSwitch (scan_plan.stage_scan_frame_table) — keep them in sync.
namespace StageScan
{
    // The "stagescan" of a /motor_act request. Returns the body of the reply. The end
    // says how many "frames" were triggered. The scan ends at the first move that does not
    // get where it should, with the end of that move, and at a light that does not switch, with
    // "error". Positions and steps in motor steps:
    //   {"stopped":1}                                        stops the scan that runs
    //   {"paused":1}, {"paused":0}                           waits before the next move, lights off; goes on
    //   {"triggered":17}                                     the host has triggered the camera for frame 17
    //   {"xStart":0,"yStart":0,"zStart":0,                   without one: from where the axis stands
    //    "xStep":500,"yStep":500,"zStep":100,"nX":5,"nY":5,"nZ":3,"zicZac":1,
    //    "coordinates":[{"x":100,"y":200},{"x":300,"y":400,"z":10}],   instead of the grid
    //    "speed":20000,"acceleration":1000000,
    //    "tPre":50,"tTrig":1,"tPost":50,                     ms: light on, trigger pulse, exposure
    //    "illumination":[0,100,0,0,0],"led":0,               lasers 0 to 4 and the LED array, one frame each
    //    "nonstop":0,                                        1: sweep each row, trigger on the way
    //    "hostTrigger":0}                                    1: tPost begins with "triggered"; "error" when it does not come in 5 s
    cJSON *act(cJSON *settings, int qid);
}

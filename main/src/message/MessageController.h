#include <PinConfig.h>
#pragma once
#include "cJSON.h"

namespace MessageController
{
    int act(cJSON * ob);
    cJSON * get(cJSON *  ob);
    void sendMesageSerial(int key, int value);
    void setup();
    void loop();
    
    // Buttons of the gamepad: each tells the host that it was pressed
    void triangle_changed_event(int pressed);
    void cross_changed_event(int pressed);
    void circle_changed_event(int pressed);
    void square_changed_event(int pressed);
};

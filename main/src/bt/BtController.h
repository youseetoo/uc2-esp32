
#pragma once
#include <PinConfig.h>
#include "esp_err.h"
#ifdef PSXCONTROLLER
#include "PSController.h"
#endif
#include "cJSON.h"
#include "HidGamePad.h"

namespace BtController
{

    static int8_t sgn(int val);
    #ifdef PSXCONTROLLER
    static PSController * psx = nullptr;
    void setupPS(char* mac, int type);
    void connectPsxController(char* mac, int type);
    #endif
    

    #define PAIR_MAX_DEVICES 20
    static char bda_str[18];

    static uint32_t updateRateMS = 100; // update every 100ms
    static uint32_t lastUpdate = 0;    // last update time
    

    void setup();
    void loop();
    cJSON * scanForDevices(cJSON *  doc);
    void removeAllPairedDevices();
    void setMacAndConnect(char* m);
    void disconnect();

    void removePairedDevice(char* pairedmac);
    cJSON * getPairedDevices(cJSON * doc);
    char * bda2str(const uint8_t *bda, char *str, size_t size);
    bool connectToServer();
    void btControllerLoop(void *p);
    void setCrossChangedEvent(void (*cross_changed_event)(int pressed));
    void setCircleChangedEvent(void(*circle_changed_event)(int pressed));
    void setShareChangedEvent(void (*share_changed_event)(int pressed));
    void setOptionsChangedEvent(void (*options_changed_event)(int pressed));
    void setTriangleChangedEvent(void (*triangle_changed_event)(int pressed));
    void setSquareChangedEvent(void (*square_changed_event)(int pressed));
    void setDpadChangedEvent(void (*dpad_changed_event)(Dpad::Direction pressed));
    void setConnectedEvent(void (*connected_event)()); // before the first stick values of a new connection
    void setXYZAChangedEvent(void (*xyza_changed_event)(int x, int y,int z, int a));
    void setAnalogControllerChangedEvent(void (*analogcontroller_event)(int left, int right, bool r1, bool r2, bool l1, bool l2));
    
    // PS4 Trackpad support
    enum SwipeDirection {
        SWIPE_NONE = 0,
        SWIPE_LEFT = 1,
        SWIPE_RIGHT = 2,
        SWIPE_UP = 3,
        SWIPE_DOWN = 4
    };
    
    struct TouchData {
        bool isActive;
        uint16_t x;
        uint16_t y;
        uint8_t id;
    };
    
    struct TrackpadData {
        uint8_t reportCounter;
        TouchData touch1;
        TouchData touch2;
    };
    
    void setTrackpadSwipeEvent(void (*trackpad_swipe_event)(SwipeDirection direction));
    void setTrackpadTouchEvent(void (*trackpad_touch_event)(TouchData touch1, TouchData touch2));
};
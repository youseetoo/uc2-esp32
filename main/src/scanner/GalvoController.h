/**
 * @file GalvoController.h
 * @brief Galvo scanner controller with JSON API, CAN support, and preferences storage
 * 
 * Features:
 * - JSON API for configuration and control
 * - CAN bus integration (master sends to slave, slave executes)
 * - Preferences storage for persistent config
 * - Auto-start with saved config on boot
 * - Infinite scanning mode (frame_count = 0)
 */

#pragma once

#include "cJSON.h"
#include "HighSpeedScannerCore.h"
#include "GalvoDAC.h"
#include <Preferences.h>

// Preferences namespace
#define GALVO_PREFS_NAMESPACE "galvo"

/**
 * @brief Galvo command word (OD 0x2602) values — shared master/slave protocol.
 *
 * The command word is a "doorbell": the master writes a nonzero code via SDO,
 * the slave processes it in syncRpdoToModules_slave() and clears the word back
 * to GALVO_CMD_IDLE (0). Therefore 0 MUST mean "no pending command" — it must
 * NOT be reused as an explicit stop. Previously stop==0 collided with the
 * cleared state, so the self-clear on the cycle right after a start looked like
 * a fresh "stop 0" command and immediately halted every scan. Stop now has its
 * own nonzero code (GALVO_CMD_STOP).
 */
enum GalvoCommandWord : uint8_t {
    GALVO_CMD_IDLE   = 0,  // no pending command (cleared state — never a stop)
    GALVO_CMD_GOTO   = 1,  // move to target XY
    GALVO_CMD_LINE   = 2,  // single-line scan
    GALVO_CMD_RASTER = 3,  // raster scan
    GALVO_CMD_STOP   = 4,  // stop scanning
    GALVO_CMD_ESTOP  = 5,  // emergency stop
    GALVO_CMD_CIRCLE = 6,  // circle (ring) scan with the parameters in OD 0x2611
};

/**
 * @brief OD 0x2611 (galvo_circle), an array of int32: what each sub-index carries.
 *
 * Centre and radii travel in 16-bit units (CAN_BITS) so the DAC8563 board keeps
 * its full resolution; a 12-bit host value v is sent as v << 4. Master
 * (DeviceRouter) and slave (CANopenModule) both use circleToCan / circleFromCan.
 */
namespace GalvoCircleSub {
// SUB_ prefix: Arduino defines RX, RX2, TX ... as pin macros
constexpr uint8_t SUB_CX = 1, SUB_CY = 2, SUB_RX = 3, SUB_RY = 4, SUB_POINTS = 5,
                  SUB_PERIOD_US = 6, SUB_TURNS = 7, SUB_TRIGGER_EVERY = 8, SUB_PHASE_MDEG = 9,
                  SUB_RX2 = 10, SUB_RY2 = 11, SUB_FLAGS = 12, SUB_TRIG_WIDTH_US = 13;
constexpr uint8_t COUNT = 13;
constexpr int CAN_BITS = 16;
constexpr uint32_t FLAG_LINE_TRIGGER = 1u << 0;
constexpr uint32_t FLAG_LASER_GATE = 1u << 1;
}  // namespace GalvoCircleSub

/**
 * @brief OD 0x260F: bits 0-6 enable_trigger, bit 7 hw_pixel_clock.
 *
 * The clock bit is only set together with a trigger: satellites without it treat
 * any non-zero value as "trigger on", and without triggers there is no pixel
 * clock anyway.
 */
constexpr uint8_t galvoPackTrigger(uint8_t trigger, bool hwClock) {
    return (trigger & 0x7F) ? (uint8_t)((trigger & 0x7F) | (hwClock ? 0x80 : 0)) : 0;
}
constexpr uint8_t galvoTriggerMode(uint8_t od) { return od & 0x7F; }
constexpr uint8_t galvoHwClock(uint8_t od) { return od >> 7; }
static_assert(galvoPackTrigger(1, false) == 1 && galvoPackTrigger(0, true) == 0, "old satellites");
static_assert(galvoTriggerMode(galvoPackTrigger(1, true)) == 1 && galvoHwClock(galvoPackTrigger(1, true)) == 1 &&
              galvoHwClock(galvoPackTrigger(1, false)) == 0, "round trip");

/**
 * @brief CAN wire format header for arbitrary point transmission
 * 
 * Wire format: [TriggerMode (1 byte)] [PointCount (2 bytes)] [Points (8 bytes each)]
 */
#pragma pack(push, 1)
struct GalvoPointsHeader {
    uint8_t trigger_mode;    // TriggerMode enum value
    uint16_t point_count;    // Number of points
} __attribute__((packed));
#pragma pack(pop)

/**
 * @brief GalvoData structure for CAN bus communication
 * 
 * Uses legacy field names for CAN protocol compatibility.
 * This structure is transmitted over CAN between master and slave.
 */
struct GalvoData {
    int32_t X_MIN = 500;           // Min X position (0-4095)
    int32_t X_MAX = 3500;          // Max X position (0-4095)
    int32_t Y_MIN = 500;           // Min Y position (0-4095)
    int32_t Y_MAX = 3500;          // Max Y position (0-4095)
    int32_t STEP = 256;            // Step size (used as nx/ny)
    int32_t tPixelDwelltime = 1;   // Dwell time in µs (sample_period_us)
    int32_t nFrames = 0;           // Number of frames (0=infinite)
    int32_t pre_samples = 4;       // Blanking samples before imaging
    int32_t fly_samples = 16;      // Flyback samples (cosine ease)
    int32_t line_settle_samples = 0; // Settling samples after flyback
    int32_t trig_delay_us = 0;     // Trigger delay after position update
    int32_t trig_width_us = 1;     // Trigger pulse width
    int32_t enable_trigger = 1;    // Enable pixel trigger output
    bool fastMode = false;         // Fast mode flag (unused, kept for compatibility)
    bool isRunning = false;        // Running state
    bool bidirectional = false;    // Bidirectional scan mode
    int qid = 0;                   // Queue ID
    
    // Convert to ScanConfig
    ScanConfig toScanConfig() const {
        ScanConfig cfg;
        cfg.x_min = (uint16_t)X_MIN;
        cfg.x_max = (uint16_t)X_MAX;
        cfg.y_min = (uint16_t)Y_MIN;
        cfg.y_max = (uint16_t)Y_MAX;
        cfg.nx = (uint16_t)STEP;
        cfg.ny = (uint16_t)STEP;
        cfg.sample_period_us = (uint16_t)tPixelDwelltime;
        cfg.frame_count = (uint16_t)nFrames;
        cfg.pre_samples = (uint16_t)pre_samples;
        cfg.fly_samples = (uint16_t)fly_samples;
        cfg.line_settle_samples = (uint16_t)line_settle_samples;
        cfg.trig_delay_us = (uint16_t)trig_delay_us;
        cfg.trig_width_us = (uint16_t)trig_width_us;
        cfg.enable_trigger = (uint8_t)enable_trigger;
        cfg.bidirectional = bidirectional ? 1 : 0;
        return cfg;
    }
    
    // Create from ScanConfig
    static GalvoData fromScanConfig(const ScanConfig& cfg, bool running = false) {
        GalvoData data;
        data.X_MIN = cfg.x_min;
        data.X_MAX = cfg.x_max;
        data.Y_MIN = cfg.y_min;
        data.Y_MAX = cfg.y_max;
        data.STEP = cfg.nx;
        data.tPixelDwelltime = cfg.sample_period_us;
        data.nFrames = cfg.frame_count;
        data.pre_samples = cfg.pre_samples;
        data.fly_samples = cfg.fly_samples;
        data.line_settle_samples = cfg.line_settle_samples;
        data.trig_delay_us = cfg.trig_delay_us;
        data.trig_width_us = cfg.trig_width_us;
        data.enable_trigger = cfg.enable_trigger;
        data.isRunning = running;
        data.bidirectional = (cfg.bidirectional != 0);
        return data;
    }
};

/**
 * @brief Galvo scanner controller (static class)
 * 
 * All methods are static - no instance needed.
 * On master: forwards commands via CAN
 * On slave: controls local galvo hardware
 */
class GalvoController
{
public:
    // Static API (called from main.cpp, SerialProcess, RestApi)
    static void setup();
    static void loop();
    static cJSON* get(cJSON* doc);
    static cJSON* act(cJSON* doc);
    
    // Command processing
    static cJSON* processCommand(cJSON* doc);
    // Coordinates in replies are in `bits`-bit units (12 unless the host asked otherwise)
    static cJSON* getStatus(int bits = GalvoCodes::API_BITS);
    static cJSON* getConfig(int bits = GalvoCodes::API_BITS);
    
    // Configuration persistence
    static bool saveConfig();
    static bool loadConfig();
    
    // Direct control (for CAN receiver). X/Y arguments are in `bits`-bit host units
    // (12 by default: the CAN protocol and ImSwitch) and converted to DAC codes here.
    static void start() { scanner_.start(); }
    static void stop() { scanner_.stop(); }
    // Park: stop any running scan and drive the DAC straight to (x, y).
    static void gotoXY(uint16_t x, uint16_t y, int bits = GalvoCodes::API_BITS);
    static bool isRunning() { return scanner_.getStatus().running; }
    static bool setConfig(const ScanConfig& cfg, int bits = GalvoCodes::API_BITS);
    static ScanConfig getCurrentConfig() { return scanner_.getConfig(); }  // DAC codes

    // Arbitrary point scan control
    // Converts `points` in place: a second 2 KB array does not fit on the 6 KB CO_MAIN stack.
    static bool setArbitraryPoints(ArbitraryScanPoint* points, uint16_t count,
                                   int bits = GalvoCodes::API_BITS);
    static void setScanMode(ScanMode mode) { scanner_.setScanMode(mode); }
    static ScanMode getScanMode() { return scanner_.getScanMode(); }
    static void setTriggerMode(TriggerMode mode) { scanner_.setTriggerMode(mode); }
    static TriggerMode getTriggerMode() { return scanner_.getTriggerMode(); }

    // Circle (ring) scan. `host` holds centre and radii in `bits`-bit units.
    static bool setCircle(const CircleConfig& host, int bits = GalvoCodes::API_BITS,
                          const char** why = nullptr);
    // {"cx","cy","r"|"rx","ry", "r2"|"rx2","ry2", "points", "period_us"|"freq_hz",
    //  "turns", "trigger_every", "phase_deg", "line_trigger", "laser_gate",
    //  "trig_width_us"} -> config in `bits`-bit units; false + why on bad input
    static bool parseCircleJson(cJSON* json, int bits, CircleConfig& out, const char** why);
    static cJSON* circleToJson(const CircleConfig& cfg, int cfgBits, int bits);
    // OD 0x2611 wire format (see GalvoCircleSub); `subs` has GalvoCircleSub::COUNT entries
    static void circleToCan(const CircleConfig& host, int bits, int32_t* subs);
    static CircleConfig circleFromCan(const int32_t* subs);  // 16-bit units

private:
    // Hardware (only used on slave)
    static GalvoDAC dac_;
    static HighSpeedScannerCore scanner_;
    static Preferences prefs_;
    static bool initialized_;
    static bool auto_start_enabled_;
    static unsigned long last_status_print_;
    
    // Helpers
    static bool parseJsonConfig(cJSON* json, ScanConfig& config, int bits);
    static cJSON* configToJson(const ScanConfig& config, int bits = GalvoCodes::API_BITS);
    static int requestBits(cJSON* doc);  // "bits" of a JSON command, 12 if absent
};

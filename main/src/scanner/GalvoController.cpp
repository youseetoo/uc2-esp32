/**
 * @file GalvoController.cpp
 * @brief Galvo scanner controller implementation
 *
 * Static class - no instance/singleton pattern needed.
 * Master mode (NODE_ROLE==1): forwards commands via DeviceRouter/CANopen
 * Slave mode: controls local galvo hardware
 */

#include "GalvoController.h"
#include "esp_log.h"
#include <cstring>
#include <stdio.h>
#include "PinConfig.h"

#ifdef CAN_CONTROLLER_CANOPEN
#include "../canopen/DeviceRouter.h"
#endif

static const char *TAG = "GalvoCtrl";

// Use printf for guaranteed output
#define GALVO_LOG(fmt, ...) printf("[%s] " fmt "\n", TAG, ##__VA_ARGS__)

// Static member definitions
GalvoDAC GalvoController::dac_;
HighSpeedScannerCore GalvoController::scanner_;
Preferences GalvoController::prefs_;
bool GalvoController::initialized_ = false;
bool GalvoController::auto_start_enabled_ = true; // Enable auto-start by default
unsigned long GalvoController::last_status_print_ = 0;

void GalvoController::setup()
{
 
#if defined(CAN_CONTROLLER_CANOPEN) && (NODE_ROLE == 1)
    // Host/Master mode - only forward commands via DeviceRouter, no local hardware
    initialized_ = true;
    log_i("Running in MASTER mode (DeviceRouter command forwarding only)");
    return;
#else
    delay(2000); // Wait for CAN bus to stabilize
    // Satellite/Slave mode - initialize actual hardware
    GALVO_LOG("Running in SLAVE mode (local hardware)");

    // Get pin configuration from global pinConfig.
    // Pins are stored as uint8_t; the "disabled" sentinel (-1) wraps to 255,
    // so cast through int8_t to recover -1 for unconfigured pins.
    int sdi_pin = pinConfig.galvo_sdi;
    int sck_pin = pinConfig.galvo_sck;
    int cs_pin = pinConfig.galvo_cs;
    int ldac_pin = pinConfig.galvo_ldac;
    int trig_pixel = (int8_t)pinConfig.galvo_trig_pixel;
    int trig_line = (int8_t)pinConfig.galvo_trig_line;
    int trig_frame = (int8_t)pinConfig.galvo_trig_frame;
    int laser_pin = (int8_t)pinConfig.galvo_laser;

    GALVO_LOG("Pin configuration:");
    GALVO_LOG("  SPI: SDI=%d, SCK=%d, CS=%d, LDAC=%d",
              sdi_pin, sck_pin, cs_pin, ldac_pin);
    GALVO_LOG("  Triggers: Pixel=%d, Line=%d, Frame=%d, Laser=%d",
              trig_pixel, trig_line, trig_frame, laser_pin);

    // Initialize DAC
    GALVO_LOG("Initializing %s DAC (%d bit)...", GalvoDAC::NAME, GalvoCodes::BITS);
    if (!dac_.init(sdi_pin, sck_pin, cs_pin, ldac_pin))
    {
        GALVO_LOG("ERROR: DAC initialization failed!");
        return;
    }
    GALVO_LOG("DAC initialized successfully");

    // Test DAC output - park at center
    GALVO_LOG("Testing DAC - parking at center (%u, %u)", GalvoCodes::CENTER, GalvoCodes::CENTER);
    dac_.setX(GalvoCodes::CENTER);
    dac_.setY(GalvoCodes::CENTER);
    dac_.ldacPulse();

    // Initialize scanner
    GALVO_LOG("Initializing scanner core...");
    if (!scanner_.init(&dac_, trig_pixel, trig_line, trig_frame, laser_pin))
    {
        GALVO_LOG("ERROR: Scanner initialization failed!");
        return;
    }
    GALVO_LOG("Scanner core initialized");

    // Create scanner task on Core 0 (not Core 1 where main loop runs!)
    // This prevents the watchdog issue - main loop runs on Core 1
    GALVO_LOG("Creating scanner task on Core 0...");
    if (!scanner_.createTask(0, configMAX_PRIORITIES - 2))
    {
        GALVO_LOG("ERROR: Failed to create scanner task!");
        return;
    }
    GALVO_LOG("Scanner task created on Core 0");

    // Load saved configuration from preferences
    GALVO_LOG("Loading configuration from preferences...");
    if (loadConfig())
    {
        GALVO_LOG("Configuration loaded from preferences");
    }
    else
    {
        GALVO_LOG("No saved config - using defaults");
        ScanConfig cfg; // Uses default values
        scanner_.setConfig(cfg);
    }

    // Check auto-start preference
    prefs_.begin(GALVO_PREFS_NAMESPACE, true);
    auto_start_enabled_ = prefs_.getBool("auto_start", true); // Default true
    prefs_.end();

#endif
    initialized_ = true;

    // Auto-start scanning if enabled
    if (auto_start_enabled_)
    {
        GALVO_LOG("Auto-start enabled - starting scanner...");
        scanner_.start();
    }
    else
    {
        GALVO_LOG("Auto-start disabled - scanner idle");
    }

    GALVO_LOG("====================================");
    GALVO_LOG("GalvoController setup complete!");
    GALVO_LOG("====================================");
}

void GalvoController::loop()
{
    if (!initialized_)
        return;

#if defined(CAN_CONTROLLER_CANOPEN) && (NODE_ROLE == 1)
    // Master mode - nothing to do in loop
    return;
#endif

    // Print status every 5 seconds when running
    unsigned long now = millis();
    if (now - last_status_print_ >= 5000)
    {
        last_status_print_ = now;

        ScannerStatus status = scanner_.getStatus();
        if (status.running)
        {
            GALVO_LOG("Status: frame=%lu, line=%d, overruns=%lu",
                      (unsigned long)status.current_frame,
                      status.current_line,
                      (unsigned long)status.timing_overruns);
        }
    }
}

cJSON *GalvoController::get(cJSON *doc)
{
    // Echo the request qid so the host serial layer can match this status reply
    // to its command (LOCAL/standalone analog of the REMOTE fix in DeviceRouter).
    cJSON *resp = getStatus(requestBits(doc));
    cJSON *qidItem = doc ? cJSON_GetObjectItem(doc, "qid") : nullptr;
    if (resp && qidItem && cJSON_IsNumber(qidItem) && !cJSON_GetObjectItem(resp, "qid"))
        cJSON_AddNumberToObject(resp, "qid", qidItem->valuedouble);
    return resp;
}

cJSON *GalvoController::act(cJSON *doc)
{/*
    === RASTER SCAN (existing) ===
    {"task": "/galvo_act", "config": {"nx": 256, "ny": 256, "x_min": 500, "x_max": 3500, "y_min": 500, "y_max": 3500, "sample_period_us": 1000, "frame_count": 10, "bidirectional": false}}
    full:
    {"task":"/state_get"}
    {"task": "/galvo_act", "config": {"nx":256,"ny":256,"x_min":500,"x_max":3500,"y_min":500,"y_max":3500,"pre_samples":0,"fly_samples":0,"sample_period_us":0,"enable_trigger":true,"apply_x_lut":0,"frame_count":0,"bidirectional":false}}
    {"task": "/galvo_act", "config": {"nx":256,"ny":256,"x_min":500,"x_max":3500,"y_min":500,"y_max":3500,"pre_samples":0,"fly_samples":0,"sample_period_us":0,"trig_delay_us":0,"trig_width_us":20,"line_settle_samples":0,"enable_trigger":1,"apply_x_lut":0,"frame_count":0,"bidirectional":false}}
    {"task": "/galvo_act", "config": {"nx":100,"ny":100,"x_min":500,"x_max":1500,"y_min":500,"y_max":1500,"pre_samples":16,"fly_samples":16,"sample_period_us":20,"trig_delay_us":0,"trig_width_us":20,"line_settle_samples":0,"enable_trigger":1,"apply_x_lut":0,"frame_count":0,"bidirectional":true}}

    === ARBITRARY POINT SCAN (new) ===
    {"task":"/galvo_act", "points":[{"x":1024,"y":2048,"dwell_us":1000},{"x":1500,"y":2100,"dwell_us":1000},{"x":2000,"y":2500,"dwell_us":1000}]}
    With trigger mode: # TODO: Check if this is actually working, right now it produces weird issues
    {"task":"/galvo_act", "laser_trigger":"CONTINUOUS", "points":[{"x":1024,"y":2048,"dwell_us":500},{"x":2000,"y":2500,"dwell_us":500}]}
    {"task":"/galvo_act", "laser_trigger": "AUTO", "points": [{"x": 299, "y": 199, "dwell_us": 500, "laser_intensity": 128}, {"x": 440, "y": 270, "dwell_us": 500, "laser_intensity": 128}]}'
    === CIRCLE (ring TIRF, spinning spot) ===
    {"task":"/galvo_act", "circle": {"cx":2048, "cy":2048, "r":300, "points":100, "period_us":5000}}
    {"task":"/galvo_act", "circle": {"r":300, "freq_hz":200, "trigger_every":10, "line_trigger":true}}
    {"task":"/galvo_act", "circle": {"rx":300, "ry":310, "r2":340, "trigger_every":10, "turns":200}}
    cx/cy centre, r or rx/ry radius (12-bit units unless "bits"), points per turn (8-1024),
    period_us or freq_hz per turn (one 200 us host slot is taken out of it), turns (0 = until
    stopped), trigger_every = frame pin pulse every n turns (0 = none), r2/rx2/ry2 = radius on
    every other frame, phase_deg = start angle, line_trigger = line pin pulse every turn,
    laser_gate = laser pin HIGH while circling, trig_width_us = marker width (default 10).
    {"task":"/galvo_act", "stop":true}

    === TRIGGER OVERRIDE ===
    {"task":"/galvo_act", "laser_trigger":"HIGH"}
    {"task":"/galvo_act", "laser_trigger":"LOW"}
    {"task":"/galvo_act", "laser_trigger":"AUTO"}

    === STOP ===
    {"task":"/galvo_act", "stop":true}

    === COORDINATE UNITS ===
    x/y (config, points, galvo park, x_lut) are 12-bit units unless "bits" says otherwise:
    {"task":"/galvo_act", "bits":16, "config":{"x_min":8000,"x_max":57535, ...}}
    Replies use the same units; /galvo_get reports "dac" and "dac_bits" of the board.
    */
    return processCommand(doc);
}

cJSON *GalvoController::processCommand(cJSON *doc)
{
    
    cJSON *response = cJSON_CreateObject();

#if defined(CAN_CONTROLLER_CANOPEN) && (NODE_ROLE == 1)
    // ========== MASTER MODE - Forward commands via DeviceRouter ==========
    GALVO_LOG("Master mode - routing via DeviceRouter");

    cJSON *routed = DeviceRouter::handleGalvoAct(doc);
    if (routed)
    {
        cJSON_Delete(response);
        return routed;
    }

    cJSON_AddBoolToObject(response, "success", false);
    cJSON_AddStringToObject(response, "error", "Master mode - DeviceRouter returned no response");
    return response;

#else
    // ========== SLAVE MODE - Execute commands locally ==========
    GALVO_LOG("Slave mode - processing command");

    // Coordinates in this command are in `bits`-bit units (default 12; 16 on the
    // DAC8563 board gives full resolution). They become DAC codes here.
    const int bits = requestBits(doc);
    if (bits == 0) {
        cJSON_AddBoolToObject(response, "success", false);
        cJSON_AddStringToObject(response, "error", "bits must be 1..16");
        return response;
    }
    const uint32_t vmax = GalvoCodes::maxFor(bits);

    // Check for stop command
    cJSON *stop_cmd = cJSON_GetObjectItem(doc, "stop");
    if (stop_cmd && cJSON_IsTrue(stop_cmd))
    {
        GALVO_LOG("STOP command received");
        scanner_.stop();
        cJSON_AddBoolToObject(response, "success", true);
        cJSON_AddStringToObject(response, "message", "Scanning stopped");
        return response;
    }
    // Check for laser_trigger manual override
    cJSON *laser_trigger = cJSON_GetObjectItem(doc, "laser_trigger");
    if (laser_trigger && cJSON_IsString(laser_trigger))
    {
        const char* trigger_str = cJSON_GetStringValue(laser_trigger);
        GALVO_LOG("LASER_TRIGGER command: %s", trigger_str);
        
        TriggerMode mode = TRIGGER_AUTO;
        if (strcmp(trigger_str, "HIGH") == 0) {
            mode = TRIGGER_HIGH;
        } else if (strcmp(trigger_str, "LOW") == 0) {
            mode = TRIGGER_LOW;
        } else if (strcmp(trigger_str, "AUTO") == 0) {
            mode = TRIGGER_AUTO;
        } else if (strcmp(trigger_str, "CONTINUOUS") == 0) {
            mode = TRIGGER_CONTINUOUS;
        } else {
            cJSON_AddBoolToObject(response, "success", false);
            cJSON_AddStringToObject(response, "error", "Invalid trigger mode (use AUTO, HIGH, LOW, or CONTINUOUS)");
            return response;
        }
        
        scanner_.setTriggerMode(mode);
        cJSON_AddBoolToObject(response, "success", true);
        cJSON_AddStringToObject(response, "message", "Trigger mode set");
        return response;
    }

    // Check for arbitrary points array
    cJSON *points_array = cJSON_GetObjectItem(doc, "points");
    if (points_array && cJSON_IsArray(points_array))
    {
        int point_count = cJSON_GetArraySize(points_array);
        GALVO_LOG("POINTS command received: %d points", point_count);
        
        if (point_count == 0 || point_count > SCANNER_MAX_ARBITRARY_POINTS) {
            cJSON_AddBoolToObject(response, "success", false);
            cJSON_AddStringToObject(response, "error", "Invalid point count (1-256)");
            return response;
        }
        
        ArbitraryScanPoint points[SCANNER_MAX_ARBITRARY_POINTS];
        
        for (int i = 0; i < point_count; ++i) {
            cJSON *point = cJSON_GetArrayItem(points_array, i);
            if (!point || !cJSON_IsObject(point)) {
                cJSON_AddBoolToObject(response, "success", false);
                cJSON_AddStringToObject(response, "error", "Invalid point format");
                return response;
            }
            
            cJSON *x_item = cJSON_GetObjectItem(point, "x");
            cJSON *y_item = cJSON_GetObjectItem(point, "y");
            cJSON *dwell_item = cJSON_GetObjectItem(point, "dwell_us");
            
            if (!x_item || !y_item || !dwell_item) {
                cJSON_AddBoolToObject(response, "success", false);
                cJSON_AddStringToObject(response, "error", "Missing x, y, or dwell_us in point");
                return response;
            }
            
            double px = cJSON_GetNumberValue(x_item);
            double py = cJSON_GetNumberValue(y_item);
            if (px < 0 || py < 0 || px > vmax || py > vmax) {
                cJSON_AddBoolToObject(response, "success", false);
                cJSON_AddStringToObject(response, "error", "Coordinate out of range (0 to 2^bits - 1)");
                return response;
            }
            points[i].x = GalvoCodes::fromBits((uint32_t)px, bits);
            points[i].y = GalvoCodes::fromBits((uint32_t)py, bits);
            points[i].dwell_us = (uint32_t)cJSON_GetNumberValue(dwell_item);
        }
        
        // Set points
        if (!scanner_.setArbitraryPoints(points, point_count)) {
            cJSON_AddBoolToObject(response, "success", false);
            cJSON_AddStringToObject(response, "error", "Failed to set points");
            return response;
        }
        
        // Switch to arbitrary scan mode
        scanner_.setScanMode(SCAN_MODE_ARBITRARY);
        
        // Check for optional trigger mode
        if (laser_trigger && cJSON_IsString(laser_trigger)) {
            const char* trigger_str = cJSON_GetStringValue(laser_trigger);
            TriggerMode mode = TRIGGER_AUTO;
            if (strcmp(trigger_str, "HIGH") == 0) mode = TRIGGER_HIGH;
            else if (strcmp(trigger_str, "LOW") == 0) mode = TRIGGER_LOW;
            else if (strcmp(trigger_str, "CONTINUOUS") == 0) mode = TRIGGER_CONTINUOUS;
            scanner_.setTriggerMode(mode);
        }
        
        // Start scanning
        GALVO_LOG("Starting arbitrary point scan with %d points", point_count);
        scanner_.start();
        
        cJSON_AddBoolToObject(response, "success", true);
        cJSON_AddStringToObject(response, "message", "Arbitrary point scan started");
        cJSON_AddNumberToObject(response, "point_count", point_count);
        return response;
    }
    // Check for save command
    cJSON *save_cmd = cJSON_GetObjectItem(doc, "save");
    if (save_cmd && cJSON_IsTrue(save_cmd))
    {
        GALVO_LOG("SAVE command received");
        bool saved = saveConfig();
        cJSON_AddBoolToObject(response, "success", saved);
        cJSON_AddStringToObject(response, "message", saved ? "Config saved" : "Save failed");
        return response;
    }

    // Check for auto_start setting
    cJSON *auto_start_cmd = cJSON_GetObjectItem(doc, "auto_start");
    if (auto_start_cmd)
    {
        bool enable = cJSON_IsTrue(auto_start_cmd);
        GALVO_LOG("AUTO_START set to %s", enable ? "true" : "false");

        prefs_.begin(GALVO_PREFS_NAMESPACE, false);
        prefs_.putBool("auto_start", enable);
        prefs_.end();

        auto_start_enabled_ = enable;
        cJSON_AddBoolToObject(response, "success", true);
        cJSON_AddStringToObject(response, "message", enable ? "Auto-start enabled" : "Auto-start disabled");
        return response;
    }

    // Circle (ring TIRF): {"circle": {"r": 300, "period_us": 5000, ...}}
    cJSON *circle_obj = cJSON_GetObjectItem(doc, "circle");
    if (circle_obj)
    {
        CircleConfig circle;
        const char *why = nullptr;
        if (!parseCircleJson(circle_obj, bits, circle, &why) || !setCircle(circle, bits, &why))
        {
            cJSON_AddBoolToObject(response, "success", false);
            cJSON_AddStringToObject(response, "error", why ? why : "Invalid circle");
            return response;
        }
        scanner_.setScanMode(SCAN_MODE_CIRCLE);
        scanner_.start();
        GALVO_LOG("CIRCLE started");
        cJSON_AddBoolToObject(response, "success", true);
        cJSON_AddStringToObject(response, "message", "Circle started");
        cJSON_AddItemToObject(response, "circle",
                              circleToJson(scanner_.getCircleConfig(), GalvoCodes::BITS, bits));
        return response;
    }

    // Check for config object (from JSON API)
    cJSON *config_obj = cJSON_GetObjectItem(doc, "config");
    if (config_obj)
    {
        GALVO_LOG("CONFIG command received - switching to RASTER mode");

        ScanConfig config = scanner_.getConfig(); // Start with current config

        // NOTE: there used to be a "bidirectional -> zero pre_samples and
        // fly_samples" block here. It tested the PREVIOUS config's flag (this
        // runs before parseJsonConfig applies the new JSON), so a scan that had
        // been bidirectional silently zeroed pre_samples/fly_samples for the
        // NEXT command whenever those keys were omitted — which made flyback
        // tuning look random. It was also redundant: buildLineProfile already
        // drops the flyback in bidirectional mode (fly = bidir ? 0 : fly_samples)
        // and pre_samples is still a useful pre-blanking hold in both modes.

        if (parseJsonConfig(config_obj, config, bits))
        {
            if (scanner_.setConfig(config))
            {
                // Switch to raster mode when config is provided
                scanner_.setScanMode(SCAN_MODE_RASTER);
                
                GALVO_LOG("Config applied, starting scanner...");
                scanner_.start();

                cJSON_AddBoolToObject(response, "success", true);
                cJSON_AddStringToObject(response, "message", "Config applied, scanning started");
                cJSON_AddItemToObject(response, "config", configToJson(config, bits));
            }
            else
            {
                GALVO_LOG("ERROR: Invalid configuration");
                cJSON_AddBoolToObject(response, "success", false);
                cJSON_AddStringToObject(response, "error", "Invalid configuration values");
            }
        }
        else
        {
            GALVO_LOG("ERROR: Failed to parse config JSON");
            cJSON_AddBoolToObject(response, "success", false);
            cJSON_AddStringToObject(response, "error", "Failed to parse config");
        }
        return response;
    }


    // Check for X LUT
    cJSON *x_lut = cJSON_GetObjectItem(doc, "x_lut");
    if (x_lut && cJSON_IsArray(x_lut))
    {
        int size = cJSON_GetArraySize(x_lut);
        GALVO_LOG("X_LUT received with %d entries", size);

        if (size == SCANNER_X_LUT_N)
        {
            uint16_t lut[SCANNER_X_LUT_N];
            for (int i = 0; i < size; ++i)
            {
                cJSON *item = cJSON_GetArrayItem(x_lut, i);
                lut[i] = GalvoCodes::fromBits((uint32_t)cJSON_GetNumberValue(item), bits);
            }
            scanner_.setXLUT(lut);
            cJSON_AddBoolToObject(response, "success", true);
            cJSON_AddStringToObject(response, "message", "X LUT applied");
        }
        else
        {
            cJSON_AddBoolToObject(response, "success", false);
            cJSON_AddStringToObject(response, "error", "X LUT must have 256 entries");
        }
        return response;
    }

    // Direct positioning / park: {"galvo": {"x": 2048, "y": 2048}}
    cJSON *galvo = cJSON_GetObjectItem(doc, "galvo");
    if (galvo)
    {
        cJSON *tx = cJSON_GetObjectItem(galvo, "x");
        cJSON *ty = cJSON_GetObjectItem(galvo, "y");
        if (tx || ty)
        {
            ScanConfig cur = scanner_.getConfig();  // DAC codes
            uint16_t x = tx ? (uint16_t)cJSON_GetNumberValue(tx) : GalvoCodes::toBits(cur.x_min, bits);
            uint16_t y = ty ? (uint16_t)cJSON_GetNumberValue(ty) : GalvoCodes::toBits(cur.y_min, bits);
            gotoXY(x, y, bits);
            cJSON_AddBoolToObject(response, "success", true);
            cJSON_AddStringToObject(response, "message", "Parked");
            return response;
        }
    }

    // Default: return status
    GALVO_LOG("No specific command, returning status");
    cJSON_Delete(response);
    return getStatus(bits);
#endif // CAN_CONTROLLER_CANOPEN Master/Slave mode selection
}

int GalvoController::requestBits(cJSON *doc)
{
    cJSON *b = doc ? cJSON_GetObjectItem(doc, "bits") : nullptr;
    if (!b) return GalvoCodes::API_BITS;
    int bits = cJSON_IsNumber(b) ? (int)cJSON_GetNumberValue(b) : 0;
    return GalvoCodes::maxFor(bits) ? bits : 0;
}

bool GalvoController::setConfig(const ScanConfig &cfg, int bits)
{
    ScanConfig c = cfg;
    c.x_min = GalvoCodes::fromBits(cfg.x_min, bits);
    c.x_max = GalvoCodes::fromBits(cfg.x_max, bits);
    c.y_min = GalvoCodes::fromBits(cfg.y_min, bits);
    c.y_max = GalvoCodes::fromBits(cfg.y_max, bits);
    return scanner_.setConfig(c);
}

bool GalvoController::setArbitraryPoints(ArbitraryScanPoint *points, uint16_t count, int bits)
{
    if (!points || count == 0 || count > SCANNER_MAX_ARBITRARY_POINTS) return false;
    for (uint16_t i = 0; i < count; ++i) {
        points[i].x = GalvoCodes::fromBits(points[i].x, bits);
        points[i].y = GalvoCodes::fromBits(points[i].y, bits);
    }
    return scanner_.setArbitraryPoints(points, count);
}

void GalvoController::gotoXY(uint16_t x, uint16_t y, int bits)
{
    // Park must NOT go through a 1x1 raster: setConfig() rejects x_min==x_max
    // ("Invalid range"), and the unconditional start() that followed re-armed
    // the PREVIOUS raster config — so "park" restarted the scan it was meant
    // to end. Stop, let the scanner task drain (it checks running_ every
    // sample), then write the DAC directly.
    scanner_.stop();
    vTaskDelay(pdMS_TO_TICKS(2)); // ponytail: no task-idle handshake; one sample period is 25 us
    const uint16_t xc = GalvoCodes::fromBits(x, bits);
    const uint16_t yc = GalvoCodes::fromBits(y, bits);
    dac_.setXY(xc, yc);
    dac_.ldacPulse();
    GALVO_LOG("Parked at DAC codes (%u, %u)", (unsigned)xc, (unsigned)yc);
}

cJSON *GalvoController::getStatus(int bits)
{
    cJSON *status = cJSON_CreateObject();

#if defined(CAN_CONTROLLER_CANOPEN) && (NODE_ROLE == 1)
    // Master mode
    cJSON_AddBoolToObject(status, "master_mode", true);
    cJSON_AddBoolToObject(status, "initialized", initialized_);
    return status;
#endif

    ScannerStatus s = scanner_.getStatus();
    cJSON_AddBoolToObject(status, "running", s.running);
    cJSON_AddNumberToObject(status, "current_frame", s.current_frame);
    cJSON_AddNumberToObject(status, "current_line", s.current_line);
    cJSON_AddNumberToObject(status, "timing_overruns", s.timing_overruns);
    cJSON_AddBoolToObject(status, "auto_start", auto_start_enabled_);
    cJSON_AddBoolToObject(status, "initialized", initialized_);

    // Add scan mode information
    ScanMode mode = scanner_.getScanMode();
    cJSON_AddStringToObject(status, "scan_mode", (mode == SCAN_MODE_RASTER) ? "RASTER"
                                                 : (mode == SCAN_MODE_CIRCLE) ? "CIRCLE" : "ARBITRARY");
    if (mode == SCAN_MODE_CIRCLE)
    {
        cJSON_AddNumberToObject(status, "turns_done", s.current_frame);
        cJSON_AddItemToObject(status, "circle",
                              circleToJson(scanner_.getCircleConfig(), GalvoCodes::BITS, bits));
    }

    // Add trigger mode information
    TriggerMode trig_mode = scanner_.getTriggerMode();
    const char* trig_str = "AUTO";
    switch (trig_mode) {
        case TRIGGER_HIGH: trig_str = "HIGH"; break;
        case TRIGGER_LOW: trig_str = "LOW"; break;
        case TRIGGER_CONTINUOUS: trig_str = "CONTINUOUS"; break;
        default: break;
    }
    cJSON_AddStringToObject(status, "trigger_mode", trig_str);

    // DAC identity; coordinates in "config" are in `bits`-bit units
    cJSON_AddStringToObject(status, "dac", GalvoDAC::NAME);
    cJSON_AddNumberToObject(status, "dac_bits", GalvoCodes::BITS);
    cJSON_AddNumberToObject(status, "bits", bits);
    cJSON_AddItemToObject(status, "config", configToJson(scanner_.getConfig(), bits));

    return status;
}

cJSON *GalvoController::getConfig(int bits)
{
    return configToJson(scanner_.getConfig(), bits);
}

bool GalvoController::saveConfig()
{
    GALVO_LOG("Saving configuration to preferences...");

    ScanConfig cfg = scanner_.getConfig();

    prefs_.begin(GALVO_PREFS_NAMESPACE, false);

    prefs_.putUShort("nx", cfg.nx);
    prefs_.putUShort("ny", cfg.ny);
    prefs_.putUShort("x_min", cfg.x_min);
    prefs_.putUShort("x_max", cfg.x_max);
    prefs_.putUShort("y_min", cfg.y_min);
    prefs_.putUShort("y_max", cfg.y_max);
    prefs_.putUShort("pre_samp", cfg.pre_samples);
    prefs_.putUShort("fly_samp", cfg.fly_samples);
    prefs_.putUShort("period_us", cfg.sample_period_us);
    prefs_.putUShort("trig_del", cfg.trig_delay_us);
    prefs_.putUShort("trig_wid", cfg.trig_width_us);
    prefs_.putUShort("settle", cfg.line_settle_samples);
    prefs_.putUChar("en_trig", cfg.enable_trigger);
    prefs_.putUChar("x_lut", cfg.apply_x_lut);
    prefs_.putUShort("frames", cfg.frame_count);
    prefs_.putBool("bidirectional", cfg.bidirectional != 0);
    prefs_.putUShort("overscan", cfg.overscan_samples);
    prefs_.putUChar("laser_blank", cfg.laser_blanking);
    prefs_.putUChar("hw_pix_clk", cfg.hw_pixel_clock);
    prefs_.putUChar("dac_bits", GalvoCodes::BITS);  // x/y above are DAC codes
    prefs_.putBool("saved", true);

    prefs_.end();

    GALVO_LOG("Configuration saved to preferences");
    return true;
}

bool GalvoController::loadConfig()
{
    GALVO_LOG("Loading configuration from preferences...");

    prefs_.begin(GALVO_PREFS_NAMESPACE, true);

    bool has_saved = prefs_.getBool("saved", false);
    if (!has_saved)
    {
        prefs_.end();
        GALVO_LOG("No saved configuration found");
        return false;
    }

    ScanConfig cfg; // keys missing from NVS keep the ScanConfig defaults
    cfg.nx = prefs_.getUShort("nx", cfg.nx);
    cfg.ny = prefs_.getUShort("ny", cfg.ny);
    // x/y are stored as codes of the DAC that saved them: 12 bit before "dac_bits"
    // existed, or a firmware for the other board
    const int sb = prefs_.getUChar("dac_bits", 12);
    auto xy = [&](const char *key, uint16_t dflt) {
        return GalvoCodes::fromBits(prefs_.getUShort(key, GalvoCodes::toBits(dflt, sb)), sb);
    };
    cfg.x_min = xy("x_min", cfg.x_min);
    cfg.x_max = xy("x_max", cfg.x_max);
    cfg.y_min = xy("y_min", cfg.y_min);
    cfg.y_max = xy("y_max", cfg.y_max);
    cfg.pre_samples = prefs_.getUShort("pre_samp", cfg.pre_samples);
    cfg.fly_samples = prefs_.getUShort("fly_samp", cfg.fly_samples);
    cfg.sample_period_us = prefs_.getUShort("period_us", cfg.sample_period_us);
    cfg.trig_delay_us = prefs_.getUShort("trig_del", cfg.trig_delay_us);
    cfg.trig_width_us = prefs_.getUShort("trig_wid", cfg.trig_width_us);
    cfg.line_settle_samples = prefs_.getUShort("settle", cfg.line_settle_samples);
    cfg.enable_trigger = prefs_.getUChar("en_trig", cfg.enable_trigger);
    cfg.apply_x_lut = prefs_.getUChar("x_lut", cfg.apply_x_lut);
    cfg.frame_count = prefs_.getUShort("frames", cfg.frame_count);
    cfg.bidirectional = prefs_.getBool("bidirectional", cfg.bidirectional != 0) ? 1 : 0;
    cfg.overscan_samples = prefs_.getUShort("overscan", cfg.overscan_samples);
    cfg.laser_blanking = prefs_.getUChar("laser_blank", cfg.laser_blanking);
    cfg.hw_pixel_clock = prefs_.getUChar("hw_pix_clk", cfg.hw_pixel_clock);

    prefs_.end();

    GALVO_LOG("Loaded config: nx=%d ny=%d x=[%d,%d] y=[%d,%d] frames=%d",
              cfg.nx, cfg.ny, cfg.x_min, cfg.x_max, cfg.y_min, cfg.y_max, cfg.frame_count);

    return scanner_.setConfig(cfg);
}

bool GalvoController::parseJsonConfig(cJSON *json, ScanConfig &cfg, int bits)
{
    if (!json)
        return false;

    cJSON *item;

    if ((item = cJSON_GetObjectItem(json, "nx")))
        cfg.nx = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "ny")))
        cfg.ny = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "x_min")))
        cfg.x_min = GalvoCodes::fromBits((uint32_t)cJSON_GetNumberValue(item), bits);
    if ((item = cJSON_GetObjectItem(json, "x_max")))
        cfg.x_max = GalvoCodes::fromBits((uint32_t)cJSON_GetNumberValue(item), bits);
    if ((item = cJSON_GetObjectItem(json, "y_min")))
        cfg.y_min = GalvoCodes::fromBits((uint32_t)cJSON_GetNumberValue(item), bits);
    if ((item = cJSON_GetObjectItem(json, "y_max")))
        cfg.y_max = GalvoCodes::fromBits((uint32_t)cJSON_GetNumberValue(item), bits);
    if ((item = cJSON_GetObjectItem(json, "pre_samples")))
        cfg.pre_samples = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "fly_samples")))
        cfg.fly_samples = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "sample_period_us")))
        cfg.sample_period_us = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "trig_delay_us")))
        cfg.trig_delay_us = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "trig_width_us")))
        cfg.trig_width_us = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "line_settle_samples")))
        cfg.line_settle_samples = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "enable_trigger")))
        cfg.enable_trigger = (uint8_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "apply_x_lut")))
        cfg.apply_x_lut = (uint8_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "frame_count")))
        cfg.frame_count = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "bidirectional")))
        cfg.bidirectional = cJSON_IsTrue(item) ? 1 : 0;
    if ((item = cJSON_GetObjectItem(json, "overscan_samples")))
        cfg.overscan_samples = (uint16_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "laser_blanking")))
        cfg.laser_blanking = (uint8_t)cJSON_GetNumberValue(item);
    if ((item = cJSON_GetObjectItem(json, "hw_pixel_clock")))
        cfg.hw_pixel_clock = (uint8_t)cJSON_GetNumberValue(item);

    GALVO_LOG("Parsed config: nx=%d ny=%d x=[%d,%d] y=[%d,%d] frames=%d, bidirectional=%d",
              cfg.nx, cfg.ny, cfg.x_min, cfg.x_max, cfg.y_min, cfg.y_max, cfg.frame_count, cfg.bidirectional);

    return true;
}

cJSON *GalvoController::configToJson(const ScanConfig &cfg, int bits)
{
    cJSON *json = cJSON_CreateObject();

    cJSON_AddNumberToObject(json, "nx", cfg.nx);
    cJSON_AddNumberToObject(json, "ny", cfg.ny);
    cJSON_AddNumberToObject(json, "x_min", GalvoCodes::toBits(cfg.x_min, bits));
    cJSON_AddNumberToObject(json, "x_max", GalvoCodes::toBits(cfg.x_max, bits));
    cJSON_AddNumberToObject(json, "y_min", GalvoCodes::toBits(cfg.y_min, bits));
    cJSON_AddNumberToObject(json, "y_max", GalvoCodes::toBits(cfg.y_max, bits));
    cJSON_AddNumberToObject(json, "pre_samples", cfg.pre_samples);
    cJSON_AddNumberToObject(json, "fly_samples", cfg.fly_samples);
    cJSON_AddNumberToObject(json, "sample_period_us", cfg.sample_period_us);
    cJSON_AddNumberToObject(json, "trig_delay_us", cfg.trig_delay_us);
    cJSON_AddNumberToObject(json, "trig_width_us", cfg.trig_width_us);
    cJSON_AddNumberToObject(json, "line_settle_samples", cfg.line_settle_samples);
    cJSON_AddNumberToObject(json, "enable_trigger", cfg.enable_trigger);
    cJSON_AddNumberToObject(json, "apply_x_lut", cfg.apply_x_lut);
    cJSON_AddNumberToObject(json, "frame_count", cfg.frame_count);
    cJSON_AddNumberToObject(json, "bidirectional", cfg.bidirectional);
    cJSON_AddNumberToObject(json, "overscan_samples", cfg.overscan_samples);
    cJSON_AddNumberToObject(json, "laser_blanking", cfg.laser_blanking);
    cJSON_AddNumberToObject(json, "hw_pixel_clock", cfg.hw_pixel_clock);
    return json;
}

// ---------------------------------------------------------------------------
// Circle (ring) scan
// ---------------------------------------------------------------------------

// Value in `from`-bit units -> `to`-bit units (rounded when narrowing)
static uint32_t rescaleBits(uint32_t v, int from, int to)
{
    if (from == to) return v;
    if (to > from) return v << (to - from);
    return (v + (1u << (from - to - 1))) >> (from - to);
}

bool GalvoController::setCircle(const CircleConfig &host, int bits, const char **why)
{
    CircleConfig c = host;
    c.cx = GalvoCodes::fromBits(host.cx, bits);
    c.cy = GalvoCodes::fromBits(host.cy, bits);
    c.rx = GalvoCodes::fromBits(host.rx, bits);
    c.ry = GalvoCodes::fromBits(host.ry, bits);
    c.rx2 = GalvoCodes::fromBits(host.rx2, bits);
    c.ry2 = GalvoCodes::fromBits(host.ry2, bits);
    return scanner_.setCircleConfig(c, why);
}

bool GalvoController::parseCircleJson(cJSON *json, int bits, CircleConfig &out, const char **why)
{
    auto fail = [&](const char *msg) {
        if (why) *why = msg;
        return false;
    };
    if (!json || !cJSON_IsObject(json)) return fail("circle must be an object");
    const uint32_t vmax = GalvoCodes::maxFor(bits);
    if (!vmax) return fail("bits must be 1..16");

    auto num = [&](const char *key, double dflt) {
        cJSON *it = cJSON_GetObjectItem(json, key);
        return (it && cJSON_IsNumber(it)) ? cJSON_GetNumberValue(it) : dflt;
    };
    auto flag = [&](const char *key) {
        cJSON *it = cJSON_GetObjectItem(json, key);
        return it && (cJSON_IsTrue(it) || (cJSON_IsNumber(it) && it->valueint != 0));
    };

    const double centre = (double)(vmax + 1) / 2.0;
    const double r = num("r", 0), r2 = num("r2", 0);
    const double v[6] = {num("cx", centre), num("cy", centre), num("rx", r), num("ry", r),
                         num("rx2", r2), num("ry2", r2)};
    for (double x : v)
        if (x < 0 || x > vmax) return fail("cx, cy and radii must be 0 .. 2^bits - 1");

    CircleConfig c;
    c.cx = (uint16_t)lround(v[0]);
    c.cy = (uint16_t)lround(v[1]);
    c.rx = (uint16_t)lround(v[2]);
    c.ry = (uint16_t)lround(v[3]);
    c.rx2 = (uint16_t)lround(v[4]);
    c.ry2 = (uint16_t)lround(v[5]);
    if (c.rx == 0 && c.ry == 0) return fail("give r (or rx and ry) > 0");

    const double pts = num("points", 100);
    if (pts < SCANNER_MIN_CIRCLE_POINTS || pts > SCANNER_MAX_CIRCLE_POINTS)
        return fail("points must be 8..1024");
    c.points = (uint16_t)pts;

    double period = num("period_us", 0);
    const double freq = num("freq_hz", 0);
    if (period <= 0 && freq > 0) period = 1e6 / freq;
    if (period <= 0) period = 5000;
    if (period > 60e6) return fail("period_us must be <= 60 s");
    c.period_us = (uint32_t)lround(period);

    const double turns = num("turns", 0);
    if (turns < 0 || turns > 4e9) return fail("turns must be >= 0");
    c.turns = (uint32_t)turns;
    const double every = num("trigger_every", 0);
    if (every < 0 || every > 65535) return fail("trigger_every must be 0..65535");
    c.trigger_every = (uint16_t)every;
    c.phase_mdeg = (int32_t)lround(fmod(num("phase_deg", 0), 360.0) * 1000.0);
    c.line_trigger = flag("line_trigger") ? 1 : 0;
    c.laser_gate = flag("laser_gate") ? 1 : 0;
    const double width = num("trig_width_us", 10);
    if (width < 0 || width > 1000) return fail("trig_width_us must be 0..1000");
    c.trig_width_us = (uint16_t)width;

    out = c;
    return true;
}

cJSON *GalvoController::circleToJson(const CircleConfig &cfg, int cfgBits, int bits)
{
    auto pos = [&](uint16_t v) { return (double)rescaleBits(v, cfgBits, bits); };
    cJSON *json = cJSON_CreateObject();
    cJSON_AddNumberToObject(json, "cx", pos(cfg.cx));
    cJSON_AddNumberToObject(json, "cy", pos(cfg.cy));
    cJSON_AddNumberToObject(json, "rx", pos(cfg.rx));
    cJSON_AddNumberToObject(json, "ry", pos(cfg.ry));
    cJSON_AddNumberToObject(json, "rx2", pos(cfg.rx2));
    cJSON_AddNumberToObject(json, "ry2", pos(cfg.ry2));
    cJSON_AddNumberToObject(json, "points", cfg.points);
    cJSON_AddNumberToObject(json, "period_us", cfg.period_us);
    cJSON_AddNumberToObject(json, "turns", cfg.turns);
    cJSON_AddNumberToObject(json, "trigger_every", cfg.trigger_every);
    cJSON_AddNumberToObject(json, "phase_deg", cfg.phase_mdeg / 1000.0);
    cJSON_AddBoolToObject(json, "line_trigger", cfg.line_trigger != 0);
    cJSON_AddBoolToObject(json, "laser_gate", cfg.laser_gate != 0);
    cJSON_AddNumberToObject(json, "trig_width_us", cfg.trig_width_us);
    if (cfg.points && cfg.period_us > SCANNER_HOST_SLOT_US)
        cJSON_AddNumberToObject(json, "sample_period_us",
                                (cfg.period_us - SCANNER_HOST_SLOT_US) / cfg.points);
    if (cfg.period_us)
        cJSON_AddNumberToObject(json, "turn_hz", 1e6 / cfg.period_us);
    cJSON_AddNumberToObject(json, "bits", bits);
    return json;
}

void GalvoController::circleToCan(const CircleConfig &host, int bits, int32_t *subs)
{
    using namespace GalvoCircleSub;
    auto up = [&](uint16_t v) { return (int32_t)rescaleBits(v, bits, CAN_BITS); };
    subs[SUB_CX - 1] = up(host.cx);
    subs[SUB_CY - 1] = up(host.cy);
    subs[SUB_RX - 1] = up(host.rx);
    subs[SUB_RY - 1] = up(host.ry);
    subs[SUB_RX2 - 1] = up(host.rx2);
    subs[SUB_RY2 - 1] = up(host.ry2);
    subs[SUB_POINTS - 1] = host.points;
    subs[SUB_PERIOD_US - 1] = (int32_t)host.period_us;
    subs[SUB_TURNS - 1] = (int32_t)host.turns;
    subs[SUB_TRIGGER_EVERY - 1] = host.trigger_every;
    subs[SUB_PHASE_MDEG - 1] = host.phase_mdeg;
    subs[SUB_FLAGS - 1] = (int32_t)((host.line_trigger ? FLAG_LINE_TRIGGER : 0) |
                                (host.laser_gate ? FLAG_LASER_GATE : 0));
    subs[SUB_TRIG_WIDTH_US - 1] = host.trig_width_us;
}

CircleConfig GalvoController::circleFromCan(const int32_t *subs)
{
    using namespace GalvoCircleSub;
    auto u16 = [](int32_t v) { return (uint16_t)(v < 0 ? 0 : (v > 65535 ? 65535 : v)); };
    CircleConfig c;
    c.cx = u16(subs[SUB_CX - 1]);
    c.cy = u16(subs[SUB_CY - 1]);
    c.rx = u16(subs[SUB_RX - 1]);
    c.ry = u16(subs[SUB_RY - 1]);
    c.rx2 = u16(subs[SUB_RX2 - 1]);
    c.ry2 = u16(subs[SUB_RY2 - 1]);
    c.points = u16(subs[SUB_POINTS - 1]);
    c.period_us = (uint32_t)(subs[SUB_PERIOD_US - 1] < 0 ? 0 : subs[SUB_PERIOD_US - 1]);
    c.turns = (uint32_t)(subs[SUB_TURNS - 1] < 0 ? 0 : subs[SUB_TURNS - 1]);
    c.trigger_every = u16(subs[SUB_TRIGGER_EVERY - 1]);
    c.phase_mdeg = subs[SUB_PHASE_MDEG - 1];
    const uint32_t flags = (uint32_t)subs[SUB_FLAGS - 1];
    c.line_trigger = (flags & FLAG_LINE_TRIGGER) ? 1 : 0;
    c.laser_gate = (flags & FLAG_LASER_GATE) ? 1 : 0;
    c.trig_width_us = u16(subs[SUB_TRIG_WIDTH_US - 1]);
    return c;
}

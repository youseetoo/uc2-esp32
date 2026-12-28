/**
 * CANopenModule.cpp
 *
 * CANopen stack integration for UC2.
 * Adapted from the MWE's uc2_canopen.cpp (proven working code) with UC2-specific
 * integration into the existing codebase:
 *   - TWAI driver init + FreeRTOS task structure from MWE
 *   - SDO client helpers from MWE
 *   - OD <-> Module sync stubs for future full integration
 *
 * Pin configuration comes from pinConfig (CAN_TX, CAN_RX) at runtime.
 * Node ID comes from runtimeConfig.canNodeId (NVS-backed).
 */
#include "CANopenModule.h"
#include "SyncHook.h"


#include "PinConfig.h"
#include "uc2_fw_version.h"
#ifdef CAN_CONTROLLER_CANOPEN

#include "../config/RuntimeConfig.h"
#include "../config/NVSConfig.h"
#include "RoutingTable.h"
#include "esp_task_wdt.h"
// Named OD constants — generated from tools/canopen/uc2_canopen_registry.yaml.
// Constants are declared here for compile-time verification; not yet used in logic.
#include "UC2_OD_Indices.h"

// SerialProcess is needed by the GPIO-slave TPDO2 sniffer (master-only) as
// well as the motor-completion path below, so it's hoisted out of the
// MOTOR_CONTROLLER block.
#include "../serial/SerialProcess.h"
#ifdef MOTOR_CONTROLLER
#include "../motor/FocusMotor.h"
#include "../motor/SyncLatch.h"
#include "../qid/QidRegistry.h"
#endif
#ifdef HOME_MOTOR
#include "../home/HomeMotor.h"
#endif
#ifdef LASER_CONTROLLER
#include "../laser/LaserController.h"
#include "../laser/LaserStrobe.h"
#endif
#ifdef LED_CONTROLLER
#include "../led/LedController.h"
#endif
#ifdef LEDPANEL_CONTROLLER
#include "../ledpanel/LedPanel.h"
#endif
#ifdef GALVO_CONTROLLER
#include "../scanner/GalvoController.h"
#endif
#ifdef TMC_CONTROLLER
#include "../tmc/TMCController.h"
#endif
// Axis fault enum (header-only; safe to include on any CAN build) for the
// EMCY code map used by emitAxisEmcy / the master EMCY consumer.
#include "../axis/AxisTypes.h"
#ifdef AXIS_CONTROLLER
#include "../axis/AxisController.h"
#endif

#include "CanOpenOTA.h"

extern "C" {
#include <CANopen.h>
#include "OD.h"
}

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_mac.h"   // esp_read_mac() — populate 0x2509 MAC + 0x1018 serialNumber
#include <strings.h>   // strcasecmp() — case-insensitive MAC compare in act()
#include "driver/gpio.h"
#include "driver/twai.h"

// ============================================================================
// Constants
// ============================================================================
#define TAG_CAN    "UC2_CAN"
#define TAG_CO     "UC2_CO"

// Task priorities (same scheme as MWE trainer)
// TWAI_ctrl is the I/O pump between CAN_TX/RX_queue and the hardware. It
// blocks on driver alerts and only runs when a frame completed or arrived,
// so it must outrank the tasks that feed it — otherwise a queued frame
// waits for the next scheduler tick instead of going out back-to-back.
#define CAN_CTRL_TASK_PRIO          5
#define CANOPEN_TASK_PRIO           3
#define CANOPEN_TMR_TASK_PRIO       4
#define CANOPEN_INT_TASK_PRIO       2

// NMT control flags.
// Boot to OPERATIONAL and STAY there. We deliberately do NOT set
// CO_NMT_ERR_ON_ERR_REG (nor CO_NMT_ERR_ON_BUSOFF_HB): a UC2 node is routinely
// alone on the bus (master powered before its slaves, a slave unplugged, ...)
// with no peer to ACK its frames, so the CAN communication error bit sets.
// Tying NMT state to that demoted the node to PRE-OPERATIONAL, where it stopped
// producing PDOs/heartbeats; and because the error never clears while alone it
// got stuck there and stayed unreachable even after the peer returned (the
// "long disconnect can't recover" symptom). Bus-off is still recovered at the
// TWAI hardware layer (CAN_ctrl_task), so a node that stays OPERATIONAL simply
// resumes talking the instant the peer reappears — no NMT round-trip needed.
#define NMT_CONTROL CO_NMT_STARTUP_TO_OPERATIONAL
#define FIRST_HB_TIME           500
// SDO server timeout: must be generous for block download OTA.
// The slave's SDO server aborts with 0x05040000 if it doesn't receive
// the next expected frame within this period.  1000ms was too tight —
// the master needs time to process the initiate response and begin
// sending sub-blocks (CAN_ctrl_task drain rate + task scheduling jitter).
#define SDO_SRV_TIMEOUT_TIME   5000
#define SDO_CLI_TIMEOUT_TIME   5000
#define SDO_CLI_BLOCK          false
#define OD_STATUS_BITS         NULL

// ============================================================================
// TWAI configuration — built at runtime from pinConfig
// ============================================================================
static const twai_filter_config_t  f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();
static const twai_timing_config_t  t_config = TWAI_TIMING_CONFIG_500KBITS();

// g_config is built in CAN_ctrl_task because CAN_TX/RX come from pinConfig
// (not available as constexpr).

// ============================================================================
// Globals (same pattern as MWE)
// ============================================================================
typedef struct { twai_message_t message; } CANMessages;

static SemaphoreHandle_t CAN_ctrl_task_sem;
static SemaphoreHandle_t s_sdoMutex = NULL;

// Updated whenever the TWAI driver reports a BUS_ERROR alert (e.g. missing
// ACK because no other node is on the bus).  Used by isNodeReachable() to
// fast-fail SDO writes when the bus is unhealthy — avoids burning ~500 ms
// per write timeout when the cable is unplugged.
static volatile uint32_t s_lastBusErrorMs = 0;
static volatile uint32_t s_lastTxOkMs = 0;   // a frame of ours that another node acknowledged

// Per-node liveness timestamp, indexed by CANopen nodeId (1..127).
// Updated from the TWAI RX drain on any frame whose source nodeId matches
// a known function code (TPDO/SDO-resp/heartbeat). Used by isNodeReachable
// to fast-fail SDO writes against absent slaves uniformly across all
// peripheral types (motor, laser, LED, galvo, ...).
static volatile uint32_t s_nodeLastSeenMs[128] = {0};

// These queues are extern'd by CO_driver_ESP32.c in the library
QueueHandle_t CAN_TX_queue;
QueueHandle_t CAN_RX_queue;

CO_t* CO = NULL;

// Strobed sweep: queue a raw frame (SYNC) ahead of everything else. The TX
// loop in CAN_ctrl_task sends it as soon as the controller is idle.
bool CANopenModule::sendRawFrameFront(uint32_t id, uint8_t dlc, const uint8_t* data)
{
    if (CAN_TX_queue == NULL || dlc > 8) return false;
    CANMessages m = {};
    m.message.identifier = id & 0x7FF;
    m.message.data_length_code = dlc;
    m.message.flags = TWAI_MSG_FLAG_NONE;
    for (uint8_t i = 0; i < dlc && data != nullptr; ++i) m.message.data[i] = data[i];
    return xQueueSendToFront(CAN_TX_queue, (void*)&m, 0) == pdTRUE;
}

bool CANopenModule::sendRawFrame(uint32_t id, uint8_t dlc, const uint8_t* data)
{
    if (CAN_TX_queue == NULL || dlc > 8) return false;
    CANMessages m = {};
    m.message.identifier = id & 0x7FF;
    m.message.data_length_code = dlc;
    m.message.flags = TWAI_MSG_FLAG_NONE;
    for (uint8_t i = 0; i < dlc && data != nullptr; ++i) m.message.data[i] = data[i];
    return xQueueSend(CAN_TX_queue, (void*)&m, 0) == pdTRUE;
}

// ============================================================================
// Multi-axis satellites (pinConfig.CAN_MULTI_AXIS_SLAVE, e.g. standalone v4)
// ----------------------------------------------------------------------------
// One 8-byte status frame per axis on COB-ID 0x480+node:
//   [0] axis 0-3  [1] status (bit0 running)  [2] homing (0 idle,1 homing,2 done,
//   3 timeout)  [3] 0x4D marker  [4..7] position, int32 little endian.
// Master: the TWAI task stores the latest frame per (node, axis);
// syncRpdoToModules_master diffs it against the cache like an RPDO slot.
// ============================================================================
static constexpr uint8_t MULTI_AXIS_MARKER = 0x4D;

// Motor status word (0x2004): bit 0 running, bit 1 heartbeat toggle (1 Hz),
// bit 2 last move was ended by a limit switch (older satellites never set it).
static constexpr uint8_t MOTOR_STATUS_LIMIT_STOP = 0x04;
struct MultiAxisRaw { int32_t pos; uint8_t status; uint8_t homing; bool valid; };
static volatile uint8_t s_maNode[CANopenModule::MULTI_AXIS_NODES] = {0};
static MultiAxisRaw     s_maRaw[CANopenModule::MULTI_AXIS_NODES][4] = {};
static RemoteSlaveState s_maState[CANopenModule::MULTI_AXIS_NODES][4] = {};
static portMUX_TYPE     s_maMux = portMUX_INITIALIZER_UNLOCKED;

static int multiAxisIndex(uint8_t nodeId)
{
    for (int i = 0; i < CANopenModule::MULTI_AXIS_NODES; i++)
        if (nodeId != 0 && s_maNode[i] == nodeId) return i;
    return -1;
}

// TWAI task context (master)
static void storeMultiAxisFrame(uint8_t nodeId, const uint8_t* d)
{
    if (d[0] >= 4 || d[3] != MULTI_AXIS_MARKER) return;
    portENTER_CRITICAL(&s_maMux);
    int i = multiAxisIndex(nodeId);
    for (int k = 0; i < 0 && k < CANopenModule::MULTI_AXIS_NODES; k++)
        if (s_maNode[k] == 0) { s_maNode[k] = nodeId; i = k; }
    if (i >= 0) {
        MultiAxisRaw& r = s_maRaw[i][d[0]];
        r.status = d[1];
        r.homing = d[2];
        r.pos    = (int32_t)((uint32_t)d[4] | ((uint32_t)d[5] << 8) |
                             ((uint32_t)d[6] << 16) | ((uint32_t)d[7] << 24));
        r.valid  = true;
    }
    portEXIT_CRITICAL(&s_maMux);
}

bool CANopenModule::isMultiAxisNode(uint8_t nodeId) { return multiAxisIndex(nodeId) >= 0; }

RemoteSlaveState* CANopenModule::remoteMotorState(uint8_t nodeId, uint8_t subAxis)
{
    int i = multiAxisIndex(nodeId);
    if (i >= 0) return subAxis < 4 ? &s_maState[i][subAxis] : nullptr;
    if (nodeId >= RPDO_FIRST_NODE && nodeId < RPDO_FIRST_NODE + REMOTE_SLAVE_SLOTS)
        return &s_remoteSlaves[nodeId - RPDO_FIRST_NODE];
    return nullptr;
}

void CANopenModule::setRemoteMotorPosition(uint8_t nodeId, uint8_t subAxis, int32_t pos)
{
    // Write the raw source first, then the cache, so the next feedback tick
    // sees no difference and does not revert to a stale value.
    int i = multiAxisIndex(nodeId);
    if (i >= 0) {
        if (subAxis >= 4) return;
        portENTER_CRITICAL(&s_maMux);
        s_maRaw[i][subAxis].pos = pos;
        portEXIT_CRITICAL(&s_maMux);
        s_maState[i][subAxis].motorPosition = pos;
    } else if (nodeId >= RPDO_FIRST_NODE && nodeId < RPDO_FIRST_NODE + REMOTE_SLAVE_SLOTS) {
        const uint8_t slot = nodeId - RPDO_FIRST_NODE;
        OD_RAM.x2001_motor_actual_position[slot] = pos;
        s_remoteSlaves[slot].motorPosition = pos;
    }
}

// Set to CO_RESET_COMM from any context to trigger a live node-ID reload
// without esp_restart(). CO_main_task checks this in its inner loop.
static volatile CO_NMT_reset_cmd_t s_requestedReset = CO_RESET_NOT;

// ============================================================================
// GPIO-slave TPDO2 forwarder (master only)
// ----------------------------------------------------------------------------
// Decode the 8-byte payload pushed by the GPIO slave and emit a serial JSON
// frame that downstream tools (ImSwitch, the PS4 bridge, …) already know how
// to consume. The format intentionally mirrors what the slave would print
// locally if /gpio_get were polled — only the transport differs.
// ============================================================================
static void forwardGpioSlaveTpdo(uint8_t nodeId, const uint8_t* d)
{
    if (!d) return;

    uint8_t  estop  = d[0];
    uint8_t  in2    = d[1];
    uint8_t  in3    = d[2];
    uint8_t  flags  = d[3];
    uint16_t adcF   = (uint16_t)d[4] | ((uint16_t)d[5] << 8);
    uint16_t adcR   = (uint16_t)d[6] | ((uint16_t)d[7] << 8);

    bool trip  = (flags & 0x01) != 0;
    bool estopFlag = (flags & 0x02) != 0;

    // Deduplicate so we only emit serial JSON on a *digital edge*.
    //
    // The slave's TPDO2 has a 1 s event-timer heartbeat (OD x1801 sub 5),
    // and OD_RAM.x2310 is rewritten with the latest filtered ADC every loop
    // tick. If we included `adcF` in the predicate, every heartbeat with the
    // same digital state but a slightly different ADC reading would
    // re-emit — which is exactly the "periodic updates we don't want"
    // symptom the bench test showed.
    //
    // Dedup keys are the digital inputs and the flags byte only. The ADC
    // values still ride in the JSON payload so downstream consumers see the
    // ADC level at the moment of the edge, but a heartbeat that brings only
    // a drifted ADC value goes silently into the bit bucket here.
    static uint8_t s_lastEstop = 0xFF, s_lastIn2 = 0xFF, s_lastIn3 = 0xFF;
    static uint8_t s_lastFlags = 0xFF;
    if (estop == s_lastEstop && in2 == s_lastIn2 && in3 == s_lastIn3 &&
        flags == s_lastFlags) {
        // Optional: heartbeat-rate log so we can confirm the slave is alive
        // without flooding serial. Once every 10 s is plenty for diagnostics.
        static uint32_t s_lastHbLogMs = 0;
        uint32_t nowMs = millis();
        if ((nowMs - s_lastHbLogMs) >= 10000) {
            s_lastHbLogMs = nowMs;
            log_d("gpio slave heartbeat  node=%u flags=0x%02X adc=%u (no edge, suppressed)",
                  nodeId, (unsigned)flags, (unsigned)adcF);
        }
        return;
    }
    s_lastEstop = estop; s_lastIn2 = in2; s_lastIn3 = in3;
    s_lastFlags = flags;
    log_i("gpio slave EDGE  node=%u estop=%u in2=%u in3=%u flags=0x%02X adc=%u",
          nodeId, (unsigned)estop, (unsigned)in2, (unsigned)in3,
          (unsigned)flags, (unsigned)adcF);

    cJSON* root = cJSON_CreateObject();
    if (!root) return;
    cJSON* gpio = cJSON_AddObjectToObject(root, "gpio");
    if (gpio) {
        // "event":1 marks this as an asynchronously PUSHED edge (TPDO2), as
        // opposed to a /gpio_get response which carries the same "gpio" key.
        // UC2-REST uses this to fire collision callbacks only on real events.
        cJSON_AddNumberToObject(gpio, "event",    1);
        cJSON_AddNumberToObject(gpio, "node",     nodeId);
        cJSON_AddNumberToObject(gpio, "estop",    estopFlag ? 1 : 0);
        cJSON_AddNumberToObject(gpio, "estopPin", estop);
        cJSON_AddNumberToObject(gpio, "in2",      in2);
        cJSON_AddNumberToObject(gpio, "in3",      in3);
        cJSON_AddNumberToObject(gpio, "flags",    flags);
        cJSON_AddNumberToObject(gpio, "trip",     trip ? 1 : 0);
        cJSON_AddNumberToObject(gpio, "filtered", adcF);
        cJSON_AddNumberToObject(gpio, "raw",      adcR);
        char* s = cJSON_PrintUnformatted(root);
        if (s) {
            SerialProcess::safeSendJsonString(s);
            free(s);
        }
    }
    cJSON_Delete(root);
}

// ============================================================================
// PTZ-bridge TPDO2 forwarder (master only)
// ----------------------------------------------------------------------------
// The PTZ keyboard bridge (UC2_canopen_bridge_ptz) pushes discrete key events
// on its TPDO2 using the shared x1A01 mapping. Payload (see PtzRouter.cpp,
// emitEventTpdo):
//   d[0] = event type (1=preset call, 2=preset set, 3=preset clear,
//          4=aux on, 5=aux off, 6=iris open, 7=iris close,
//          8=camera on/off key, 9=autoscan key)
//   d[1] = argument (preset / aux number)
//   d[2] = sequence number — dedup key across the 1 s TPDO heartbeat
//   d[3] = 0x80 magic marker ("this is a PTZ event, not GPIO state")
// Downstream (UC2-REST / ImSwitch) maps these freely, e.g. preset call 1 →
// snap image, AUX 1 on/off → laser, iris open/close → LED brightness.
// ============================================================================
static void forwardPtzSlaveTpdo(uint8_t nodeId, const uint8_t* d)
{
    if (!d || d[3] != 0x80) return; // not a PTZ event payload

    static uint8_t s_lastSeq = 0xFF;
    if (d[2] == s_lastSeq) return;  // TPDO heartbeat repeat, not a new event
    s_lastSeq = d[2];

    static const char* kTypeNames[] = {
        "none", "preset_call", "preset_set", "preset_clear",
        "aux_on", "aux_off", "iris_open", "iris_close",
        "camera_onoff", "autoscan"
    };
    const uint8_t type = d[0];
    const char* name = (type < sizeof(kTypeNames) / sizeof(kTypeNames[0]))
                           ? kTypeNames[type] : "unknown";
    log_i("ptz bridge EVENT  node=%u type=%s arg=%u seq=%u",
          nodeId, name, (unsigned)d[1], (unsigned)d[2]);

    cJSON* root = cJSON_CreateObject();
    if (!root) return;
    cJSON* ptz = cJSON_AddObjectToObject(root, "ptz");
    if (ptz) {
        cJSON_AddNumberToObject(ptz, "event", 1);
        cJSON_AddNumberToObject(ptz, "node",  nodeId);
        cJSON_AddNumberToObject(ptz, "type",  type);
        cJSON_AddStringToObject(ptz, "name",  name);
        cJSON_AddNumberToObject(ptz, "arg",   d[1]);
        cJSON_AddNumberToObject(ptz, "seq",   d[2]);
        char* s = cJSON_PrintUnformatted(root);
        if (s) {
            SerialProcess::safeSendJsonString(s);
            free(s);
        }
    }
    cJSON_Delete(root);
}

// Remote-set helper for GPIO1 / GPIO4 on the slave. id ∈ {1, 2} maps to the
// slave's DIGITAL_OUT_1 / DIGITAL_OUT_2. Pass val = -1 to fire a brief pulse
// (the slave treats 0xFF as the pulse sentinel).
bool CANopenModule_setRemoteGpio(uint8_t nodeId, uint8_t id, int val)
{
    if (id < 1 || id > 2) return false;
    uint8_t v = (val < 0) ? 0xFF : (uint8_t)(val ? 1 : 0);
    return CANopenModule::writeSDO_u8(nodeId, 0x2301, id, v);
}

// ============================================================================
// CAN controller task — manages TWAI driver, TX/RX queues, error recovery
// (Preserved from MWE with pinConfig-based GPIO)
// ============================================================================

// Only the alerts this task acts on. Do NOT use TWAI_ALERT_ALL: it includes
// TWAI_ALERT_BUS_ERROR, which fires once per bus error. A node alone on the
// bus (no peer to ACK, or cable unplugged) retransmits forever and sees
// ~20k bus errors/s; each alert woke this priority-5 task, which then spun
// at ~25 kHz and starved the priority-0/1 serial tasks — /laser_act replies
// took 1-4 s whenever the slave was not on a live bus. Bus errors are polled
// from bus_error_count instead (once per loop, ~1 kHz).
static const uint32_t CAN_CTRL_ALERTS =
    TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_TX_FAILED | TWAI_ALERT_RX_DATA |
    TWAI_ALERT_BUS_OFF | TWAI_ALERT_BUS_RECOVERED;

void CANopenModule::CAN_ctrl_task(void* arg)
{
    twai_message_t rx_message;
    CANMessages tx_msg;

    xSemaphoreTake(CAN_ctrl_task_sem, portMAX_DELAY);

    // Build general config at runtime from pinConfig pins.
    // tx_queue_len = 0: disable TWAI driver's internal TX queue entirely.
    // We use our own CAN_TX_queue and feed twai_transmit() one frame at a
    // time.  The driver-internal queue causes the tx_msg_count race
    // (assert twai.c:183 tx_msg_count >= 0) during bus-off / recovery
    // transitions because the ISR can decrement a counter that was already
    // cleared.  With tx_queue_len=0 the driver writes directly to the HW
    // TX buffer and tx_msg_count never exceeds 1.
    twai_general_config_t g_config = {
        .mode           = TWAI_MODE_NORMAL,
        .tx_io          = (gpio_num_t)pinConfig.CAN_TX,
        .rx_io          = (gpio_num_t)pinConfig.CAN_RX,
        .clkout_io      = TWAI_IO_UNUSED,
        .bus_off_io     = TWAI_IO_UNUSED,
        .tx_queue_len   = 0,
        .rx_queue_len   = 64,   // bumped from 20: a 256-B SDO chunk = ~37
                                // CAN frames hit the slave back-to-back; a
                                // small queue + 1 ms task tick can drop
                                // frames and trigger SDO server timeout
                                // (abort 0x05040000) on the OTA stream.
        .alerts_enabled = TWAI_ALERT_NONE,
        .clkout_divider = 0,
        .intr_flags     = ESP_INTR_FLAG_LEVEL1
    };

    ESP_ERROR_CHECK(twai_driver_install(&g_config, &t_config, &f_config));
    ESP_LOGI(TAG_CAN, "TWAI driver installed (TX=%d, RX=%d)",
             pinConfig.CAN_TX, pinConfig.CAN_RX);
    ESP_ERROR_CHECK(twai_start());
    ESP_LOGI(TAG_CAN, "TWAI driver started");

    twai_reconfigure_alerts(CAN_CTRL_ALERTS, NULL);

    // Flush old messages
    uint32_t alerts;
    unsigned long flushStart = millis();
    while ((millis() - flushStart) < 100) {
        twai_read_alerts(&alerts, 0);
        if (alerts & TWAI_ALERT_RX_DATA) twai_receive(&rx_message, 0);
        vTaskDelay(1);
    }

    // Main CAN I/O loop
    while (true) {
        // Block until the driver raises an alert (TX done, RX frame, bus
        // state change) so queued frames go out back-to-back at wire rate
        // instead of one per 1 ms tick — the old polling capped SDO block
        // download at ~7 KB/s. The 1-tick timeout is the fallback for frames
        // another task queued while the bus was idle; on timeout the driver
        // sets alerts = 0 so the checks below are still valid.
        twai_read_alerts(&alerts, pdMS_TO_TICKS(1));

        // Strobed sweep: the end of our own SYNC frame is the camera trigger
        // instant. Handle it before anything else in this iteration.
        if (alerts & TWAI_ALERT_TX_SUCCESS) {
            SyncHook::onTxSuccess();
            s_lastTxOkMs = millis();
        }
        if (alerts & TWAI_ALERT_TX_FAILED)  SyncHook::onTxFailed();

        // RX: drain TWAI FIFO into CAN_RX_queue (for CANopenNode to process)
        if (alerts & TWAI_ALERT_RX_DATA) {
            while (twai_receive(&rx_message, 0) == ESP_OK) {
                // SYNC timestamp / TPDO3 position latch, before the frame is
                // queued for the CANopen stack (which still processes it).
                SyncHook::onFrameReceived(rx_message);
                // Universal node liveness: any CANopen frame whose source
                // nodeId is 1..127 marks that node as alive. COB-ID layout:
                //   bits 10..7 = function code, bits 6..0 = source nodeId.
                // We accept TPDO1..4 (0x180/0x280/0x380/0x480), SDO server
                // response (0x580), and heartbeat (0x700). Note: this is
                // master-side bookkeeping — on a slave the table simply
                // reflects whatever other nodes happen to chatter.
                if (!(rx_message.flags & TWAI_MSG_FLAG_EXTD)) {
                    uint16_t cobid = rx_message.identifier & 0x7FF;
                    uint16_t fc    = cobid & 0x780;
                    uint8_t  src   = cobid & 0x7F;
                    if (src >= 1 && src <= 127 &&
                        (fc == 0x180 || fc == 0x280 || fc == 0x380 ||
                         fc == 0x480 || fc == 0x580 || fc == 0x700)) {
                        // One-time log the first time a node is heard from, so the
                        // cold-start path is observable. fc==0x700 == heartbeat/
                        // bootup, i.e. the slave announcing itself (no polling).
                        if (s_nodeLastSeenMs[src] == 0)
                            log_i("CAN node 0x%02X first seen (fc=0x%03X)", src, fc);
                        s_nodeLastSeenMs[src] = millis();
                    }

                    // ── GPIO-slave TPDO2 sniffer (master only) ───────────
                    // The master's four RPDOs are saturated by motor slots,
                    // so the GPIO slave's TPDO2 is consumed by a direct
                    // TWAI hook instead. Payload layout matches OD x1A01
                    // (4x u8 digital + 2x u16 analog).
                    if (runtimeConfig.isMaster() &&
                        pinConfig.MASTER_GPIO_SLAVE_NODE_ID > 0 &&
                        fc == 0x280 &&
                        src == (uint8_t)pinConfig.MASTER_GPIO_SLAVE_NODE_ID &&
                        rx_message.data_length_code >= 8)
                    {
                        forwardGpioSlaveTpdo(src, rx_message.data);
                    }

                    // ── PTZ-bridge TPDO2 sniffer (master only) ───────────
                    // Same transport as the GPIO slave, PTZ key-event
                    // payload (0x80 marker + seq dedup inside).
                    if (runtimeConfig.isMaster() &&
                        pinConfig.MASTER_PTZ_NODE_ID > 0 &&
                        fc == 0x280 &&
                        src == (uint8_t)pinConfig.MASTER_PTZ_NODE_ID &&
                        rx_message.data_length_code >= 8)
                    {
                        forwardPtzSlaveTpdo(src, rx_message.data);
                    }

                    // ── Multi-axis satellite status (master only) ────────
                    if (runtimeConfig.isMaster() && fc == 0x480 &&
                        rx_message.data_length_code == 8)
                    {
                        storeMultiAxisFrame(src, rx_message.data);
                    }
                }
                xQueueSend(CAN_RX_queue, (void*)&rx_message, 10);
            }
        }

        // TX: drain as many queued frames as the HW can accept per iteration.
        // Only attempt TX when the driver is actually RUNNING and the HW TX
        // buffer is free (msgs_to_tx == 0).  With tx_queue_len=0 the driver
        // never queues internally, so twai_transmit returns ESP_FAIL if the
        // buffer is busy — no risk of the tx_msg_count race.
        {
            twai_status_info_t st;
            while (twai_get_status_info(&st) == ESP_OK &&
                   st.state == TWAI_STATE_RUNNING &&
                   st.msgs_to_tx == 0)
            {
                if (xQueueReceive(CAN_TX_queue, (void*)&tx_msg, 0) != pdTRUE) break;
                esp_err_t err = twai_transmit(&tx_msg.message, 0);
                if (err != ESP_OK) {
                    // HW buffer unexpectedly busy — put the frame back
                    xQueueSendToFront(CAN_TX_queue, (void*)&tx_msg, 0);
                    break;
                }
                SyncHook::onFrameTransmitted(tx_msg.message);
            }
        }

        // Re-queue any frames CO_CANsend had to defer (bufferFull) because
        // CAN_TX_queue was full. This is the TX-complete stand-in the driver
        // documents but nothing was calling — without it a single queue-full
        // episode leaves CANtxCount>0 and CO_CANsend wedged at TX_OVERFLOW.
        // Cheap: returns immediately when nothing is pending.
        if (CO != NULL && CO->CANmodule != NULL)
            CO_CANtx_retryQueued(CO->CANmodule);

        // Bus-off: flush our TX queue (frames are now stale) then
        // trigger hardware recovery.
        if (alerts & TWAI_ALERT_BUS_OFF) {
            log_i("Bus-off — flushing TX queue and initiating recovery...");
            while (xQueueReceive(CAN_TX_queue, (void*)&tx_msg, 0) == pdTRUE) {}
            // Reconcile CANopenNode's TX bookkeeping with the now-empty queue:
            // the flushed frames left buffers stuck bufferFull=true with
            // CANtxCount>0. Without this reset, CO_CANsend returns TX_OVERFLOW
            // forever after recovery and every SDO write hangs — the exact
            // "must reboot the master after a bus-off" failure.
            if (CO != NULL && CO->CANmodule != NULL)
                CO_CANclearPendingTx(CO->CANmodule);
            twai_initiate_recovery();
        }

        // Recovery completed — the driver is now stopped; restart it.
        if (alerts & TWAI_ALERT_BUS_RECOVERED) {
            ESP_LOGI(TAG_CAN, "Bus recovered");
            twai_start();
            twai_reconfigure_alerts(CAN_CTRL_ALERTS, NULL);
        }

        // Transient bus frame errors (e.g. no ACK when master absent) are
        // polled from the driver's counter rather than taken as alerts: see
        // CAN_CTRL_ALERTS for why.
        {
            static uint32_t lastBusErrCount = 0;
            twai_status_info_t st;
            if (twai_get_status_info(&st) == ESP_OK &&
                st.bus_error_count != lastBusErrCount) {
                lastBusErrCount = st.bus_error_count;
                s_lastBusErrorMs = millis();
            }
        }
        // No vTaskDelay here: twai_read_alerts() at the top of the loop is
        // the blocking point (1 tick max), so this task never spins.
    }
}

// ============================================================================
// CANopenNode timer task — processes SYNC, RPDOs, TPDOs at 1ms
// ============================================================================
void CANopenModule::CO_tmr_task(void* arg)
{
    for (;;) {
        if (CO != NULL && !CO->nodeIdUnconfigured && CO->CANmodule->CANnormal) {
            uint32_t timeDifference_us = 1000;
            bool_t syncWas = false;

#if (CO_CONFIG_SYNC) & CO_CONFIG_SYNC_ENABLE
            syncWas = CO_process_SYNC(CO, timeDifference_us, NULL);
#endif
#if (CO_CONFIG_PDO) & CO_CONFIG_RPDO_ENABLE
            CO_process_RPDO(CO, syncWas, timeDifference_us, NULL);
#endif

            // Sync RPDO data from OD into Module commands (slave only)
            syncRpdoToModules();

            // Sync Module state back into OD for TPDOs (slave only)
            syncModulesToTpdo();

#if (CO_CONFIG_PDO) & CO_CONFIG_TPDO_ENABLE
            CO_process_TPDO(CO, syncWas, timeDifference_us, NULL);
#endif
        }

        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

// ============================================================================
// CANopenNode interrupt task — polls CAN_RX_queue for CANopen frame matching
// ============================================================================
void CANopenModule::CO_interrupt_task(void* arg)
{
    /*
    This function handles CANopen interrupts by polling the CAN_RX_queue for incoming CANopen frames and processing them accordingly.
    */
    for (;;) {
        if (CO != NULL && CO->CANmodule != NULL && CO->CANmodule->CANnormal) {
            // Drain all pending RX messages each tick for responsive SDO
            while (uxQueueMessagesWaiting(CAN_RX_queue) > 0) {
                CO_CANinterrupt(CO->CANmodule);
            }
        }
        vTaskDelay(1);
    }
}

// ============================================================================
// SDO helpers (reused from MWE trainer)
// ============================================================================
static CO_SDO_abortCode_t _read_SDO(CO_SDOclient_t* SDO_C, uint8_t nodeId,
    uint16_t index, uint8_t subIndex,
    uint8_t* buf, size_t bufSize, size_t* readSize,
    uint32_t timeoutMs = 100)
{
    /*
    This function handles SDO (Service Data Object) read operations by setting 
    up the SDO client, initiating the upload, and reading the data into the 
    provided buffer.
    */
    CO_SDO_return_t SDO_ret;

    SDO_ret = CO_SDOclient_setup(SDO_C,
        CO_CAN_ID_SDO_CLI + nodeId,
        CO_CAN_ID_SDO_SRV + nodeId, nodeId);
    if (SDO_ret != CO_SDO_RT_ok_communicationEnd) return CO_SDO_AB_GENERAL;

    SDO_ret = CO_SDOclientUploadInitiate(SDO_C, index, subIndex, timeoutMs, false);
    if (SDO_ret != CO_SDO_RT_ok_communicationEnd) return CO_SDO_AB_GENERAL;

    do {
        CO_SDO_abortCode_t abortCode = CO_SDO_AB_NONE;
        SDO_ret = CO_SDOclientUpload(SDO_C, 1000, false,
            &abortCode, NULL, NULL, NULL);
        if (SDO_ret < 0) {
            CO_SDOclientClose(SDO_C);
            log_e("Read abort: %d", SDO_ret);
            return abortCode;
        }
        // The loop task's watchdog panics after 10 s; a long timeout here
        // must not reboot the master. Harmless on unwatched tasks.
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(1));
    } while (SDO_ret > 0);

    *readSize = CO_SDOclientUploadBufRead(SDO_C, buf, bufSize);
    CO_SDOclientClose(SDO_C);
    return CO_SDO_AB_NONE;
}

// Default SDO write timeout. Bumped from 100ms because the slave's CO_tmr_task
// can take >100ms to respond when it is busy dispatching (e.g. JSON parsing,
// LedController FastLED show, FocusMotor stepping). 100ms produced spurious
// "Laser SDO failed" logs even though OD_RAM was actually updated and
// syncRpdoToModules_slave dispatched the value to the local controller.
static CO_SDO_abortCode_t _write_SDO(CO_SDOclient_t* SDO_C, uint8_t nodeId,
    uint16_t index, uint8_t subIndex,
    uint8_t* data, size_t dataSize,
    uint32_t timeoutMs = 250)
{
    /*
    This function handles SDO (Service Data Object) write operations by setting 
    up the SDO client, initiating the download, and writing the data from the 
    provided buffer.
    */
    CO_SDO_return_t SDO_ret;

    SDO_ret = CO_SDOclient_setup(SDO_C,
        CO_CAN_ID_SDO_CLI + nodeId,
        CO_CAN_ID_SDO_SRV + nodeId, nodeId);
    if (SDO_ret != CO_SDO_RT_ok_communicationEnd) return CO_SDO_AB_NO_DATA;

    SDO_ret = CO_SDOclientDownloadInitiate(SDO_C, index, subIndex, dataSize, timeoutMs, false);
    if (SDO_ret != CO_SDO_RT_ok_communicationEnd) return CO_SDO_AB_NO_DATA;

    CO_SDOclientDownloadBufWrite(SDO_C, data, dataSize);

    do {
        CO_SDO_abortCode_t abortCode = CO_SDO_AB_NONE;
        SDO_ret = CO_SDOclientDownload(SDO_C, 1000, false, false,
            &abortCode, NULL, NULL);
        if (SDO_ret < 0) {
            log_e("Write abort: %d", SDO_ret);
            
            return abortCode;
        }
        // SDO_ret constants:
        // >0: in progress (waiting for response)
        // 0: completed successfully
        // <0: error
        // We Download the information about the SDO transfer in a loop until 
        // it's complete, with a small delay to allow the CANopen stack to 
        // process incoming messages (e.g. SDO responses).
        // Feed the loop task's 10 s watchdog: the OTA size write waits up to
        // 20 s for an old slave's flash erase. Harmless on unwatched tasks.
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(1));
    } while (SDO_ret > 0);

    CO_SDOclientClose(SDO_C);
    return CO_SDO_AB_NONE;
}

// ============================================================================
// Public SDO API
// ============================================================================

// Returns true if the slave at nodeId has been heard from on the CAN bus
// within the last 5 seconds (any TPDO/SDO-response/heartbeat frame).
// Uniform across all peripheral types — replaces the old motor-only TPDO
// check + permissive "always true if NMT operational" branch that caused
// 500 ms SDO timeouts against absent laser/LED/galvo nodes during boot.
bool CANopenModule::isNodeReachable(uint8_t nodeId)
{
    if (nodeId < 1 || nodeId > 127) return false;

    if (CO == NULL || CO->NMT == NULL ||
        CO->NMT->operatingState != CO_NMT_OPERATIONAL) {
        return false;
    }

    // Recent bus errors mean the slave likely isn't ACKing; skip the SDO
    // and let the caller fall back instead of stalling for the full timeout.
    if (s_lastBusErrorMs != 0 && (millis() - s_lastBusErrorMs) < 1000) {
        return false;
    }

    uint32_t lastSeen = s_nodeLastSeenMs[nodeId];
    if (lastSeen == 0) return false;
    return (millis() - lastSeen) < 5000;
}

// Gate for SDO *command* attempts — deliberately more permissive than
// isNodeReachable():
//   * SDO is a valid service in PRE-OPERATIONAL as well as OPERATIONAL, so we
//     don't refuse just because the master briefly dropped to pre-op.
//   * UC2 slaves emit only a CANopen boot-up frame plus on-demand TPDOs (no
//     periodic heartbeat), so a node that booted a while ago looks "stale" to
//     isNodeReachable() yet is physically present and will answer. We therefore
//     attempt the SDO for any node that has EVER announced itself; the transfer
//     itself is the real liveness test. writeSDO()/readSDO() reset a node to
//     "absent" when it fails to respond at all, so a genuinely removed node
//     fast-fails on the next command instead of stalling every time.
static bool canReachForSDO(uint8_t nodeId)
{
    if (nodeId < 1 || nodeId > 127) return false;
    if (CO == NULL || CO->NMT == NULL || CO->SDOclient == NULL) return false;
    uint8_t st = CO->NMT->operatingState;
    if (st != CO_NMT_OPERATIONAL && st != CO_NMT_PRE_OPERATIONAL) return false;
    // Recent bus errors mean nobody is ACKing — let the caller fall back
    // instead of stalling for the full SDO timeout.
    if (s_lastBusErrorMs != 0 && (millis() - s_lastBusErrorMs) < 1000) return false;
    return s_nodeLastSeenMs[nodeId] != 0; // ever announced itself (boot-up/HB/TPDO/SDO-resp)
}

// Poll isNodeReachable() until it returns true or timeoutMs elapses.
// Used by OTA: after a slave reboot it takes ~1 s before the master sees
// the first TPDO/heartbeat, and we don't want the very first SDO write
// (CRC32 / size) to fail just because we asked too early.
bool CANopenModule::waitForNodeReachable(uint8_t nodeId, uint32_t timeoutMs)
{
    const uint32_t deadline = millis() + timeoutMs;
    while (millis() < deadline) {
        if (isNodeReachable(nodeId)) return true;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return isNodeReachable(nodeId);
}

bool CANopenModule::writeSDO(uint8_t nodeId, uint16_t index, uint8_t subIndex,
                             uint8_t* data, size_t dataSize,
                             uint32_t timeoutMs)
{
    /*
        writeSDO: This function writes data to a specified SDO (Service Data Object) 
        on a remote node in the CANopen network. It checks if the SDO client is 
        initialized, verifies if the target node is reachable, and then performs 
        the SDO write operation while handling potential errors and timeouts.
    */
    if (CO == NULL || CO->SDOclient == NULL) {
        log_e("SDO client not initialized");
        return false;
    }   
    // Fast-fail only for nodes that have never announced themselves; a node
    // that booted at least once is attempted even if currently quiet (see
    // canReachForSDO — slaves here have no periodic heartbeat).
    if (!canReachForSDO(nodeId)) {
        log_e("writeSDO: node 0x%02X not reachable, skipping idx=0x%04X sub=0x%02X", nodeId, index, subIndex);
        return false;
    }
    if (s_sdoMutex && xSemaphoreTake(s_sdoMutex, pdMS_TO_TICKS(200)) != pdTRUE)
    {
        log_i("writeSDO: node 0x%02X idx=0x%04X sub=0x%02X failed to take SDO mutex", nodeId, index, subIndex);
        return false;
    }
    uint32_t seenBefore = s_nodeLastSeenMs[nodeId];
    CO_SDO_abortCode_t ret = _write_SDO(CO->SDOclient, nodeId,
        index, subIndex, data, dataSize, timeoutMs);
    if (s_sdoMutex) {
        xSemaphoreGive(s_sdoMutex);
        log_i("writeSDO: node 0x%02X idx=0x%04X sub=0x%02X write %u bytes, abort=0x%08lX",
              nodeId, index, subIndex, (unsigned)dataSize, (unsigned long)ret);
    }
    if (ret != CO_SDO_AB_NONE) {
        log_e("writeSDO: node 0x%02X idx=0x%04X sub=0x%02X failed, abort=0x%08lX", nodeId, index, subIndex, (unsigned long)ret);
        // If no response frame arrived during the whole transfer (s_nodeLastSeenMs
        // unchanged), the node is gone — mark it absent so the next command
        // fast-fails instead of stalling for the full timeout again. A protocol
        // abort (node answered) leaves liveness refreshed, so we keep it.
        if (s_nodeLastSeenMs[nodeId] == seenBefore)
            s_nodeLastSeenMs[nodeId] = 0;
    }
    return (ret == CO_SDO_AB_NONE);
}

bool CANopenModule::readSDO(uint8_t nodeId, uint16_t index, uint8_t subIndex,
                            uint8_t* buf, size_t bufSize, size_t* readSize)
{
    if (CO == NULL || CO->SDOclient == NULL) return false;
    if (!canReachForSDO(nodeId)) return false;
    if (s_sdoMutex && xSemaphoreTake(s_sdoMutex, pdMS_TO_TICKS(200)) != pdTRUE) return false;
    uint32_t seenBefore = s_nodeLastSeenMs[nodeId];
    CO_SDO_abortCode_t ret = _read_SDO(CO->SDOclient, nodeId,
        index, subIndex, buf, bufSize, readSize);
    if (s_sdoMutex) xSemaphoreGive(s_sdoMutex);
    // No response at all -> mark node absent so the next call fast-fails.
    if (ret != CO_SDO_AB_NONE && s_nodeLastSeenMs[nodeId] == seenBefore)
        s_nodeLastSeenMs[nodeId] = 0;
    return (ret == CO_SDO_AB_NONE);
}

bool CANopenModule::isOperational()
{
    return (CO != NULL && CO->NMT != NULL &&
            CO->NMT->operatingState == CO_NMT_OPERATIONAL);
}

// ── Axis feedback (design v2, WP5): EMCY emit + JSON conversion ──────────────
// Reverse of AxisNotify::emcyCodeForFault — turn a manufacturer EMCY code back
// into the fault name used in the {"axisEvent":...} JSON.
static const char *axisFaultNameFromEmcy(uint16_t code)
{
    switch (code)
    {
    case 0xFF01: return "STALL";
    case 0xFF02: return "LOST_STEPS";
    case 0xFF03: return "DIVERGENCE";
    case 0xFF04: return "TIMEOUT";
    case 0xFF05: return "CAL_INVALID";
    case 0xFF06: return "CAL_FAILED";
    case 0xFF07: return "ENC_NOISE";
    default:     return "NONE";
    }
}

// Local copy of the AxisFault -> EMCY code map (kept self-contained so this file
// links on CAN builds that don't compile the axis/ module, e.g. the master).
static uint16_t axisEmcyCodeFromFault(uint8_t fault)
{
    switch (fault)
    {
    case FAULT_STALL:       return 0xFF01;
    case FAULT_LOST_STEPS:  return 0xFF02;
    case FAULT_DIVERGENCE:  return 0xFF03;
    case FAULT_TIMEOUT:     return 0xFF04;
    case FAULT_CAL_INVALID: return 0xFF05;
    case FAULT_CAL_FAILED:  return 0xFF06;
    case FAULT_ENC_NOISE:   return 0xFF07;
    default:                return 0xFF00;
    }
}

void CANopenModule::emitAxisEmcy(uint8_t axis, uint8_t fault, int32_t posErrSteps)
{
    if (CO == NULL || CO->em == NULL)
        return;
    uint16_t code = axisEmcyCodeFromFault(fault);
    // Encode the axis into a manufacturer-specific error status bit (0x30+).
    uint8_t errorBit = (uint8_t)(CO_EM_MANUFACTURER_START + (axis & 0x0F));
    CO_error(CO->em, true, errorBit, code, (uint32_t)posErrSteps);
}

#if (CO_CONFIG_EM) & CO_CONFIG_EM_CONSUMER
// Master-side EMCY consumer: convert an inbound axis-fault EMCY into the same
// {"axisEvent":{...}} JSON the standalone path emits. Runs in CO stack context
// — keep it short and non-blocking.
static void axisEmcyRxCallback(const uint16_t ident, const uint16_t errorCode,
                               const uint8_t errorRegister, const uint8_t errorBit,
                               const uint32_t infoCode)
{
    (void)errorRegister;
    // Only our manufacturer axis codes.
    if (errorCode < 0xFF01 || errorCode > 0xFF07)
        return;
    uint8_t node = (uint8_t)(ident & 0x7F); // EMCY COB-ID = 0x80 + node-id
    uint8_t axis = (errorBit >= CO_EM_MANUFACTURER_START)
                       ? (uint8_t)(errorBit - CO_EM_MANUFACTURER_START)
                       : errorBit;
    int32_t posErr = (int32_t)infoCode;

    cJSON *root = cJSON_CreateObject();
    cJSON *ev = cJSON_AddObjectToObject(root, "axisEvent");
    cJSON_AddNumberToObject(ev, "node", node);
    cJSON_AddNumberToObject(ev, "axis", axis);
    cJSON_AddStringToObject(ev, "fault", axisFaultNameFromEmcy(errorCode));
    cJSON_AddNumberToObject(ev, "posErrSteps", posErr);
    cJSON_AddNumberToObject(ev, "event", 1);
    char *json = cJSON_PrintUnformatted(root);
    if (json)
    {
        SerialProcess::safeSendJsonString(json);
        free(json);
    }
    cJSON_Delete(root);
}
#endif

// Typed SDO write helpers
bool CANopenModule::writeSDO_u8(uint8_t nodeId, uint16_t idx, uint8_t sub, uint8_t v, uint32_t timeoutMs) {
    return writeSDO(nodeId, idx, sub, &v, sizeof(v), timeoutMs);
}
bool CANopenModule::writeSDO_u16(uint8_t nodeId, uint16_t idx, uint8_t sub, uint16_t v, uint32_t timeoutMs) {
    return writeSDO(nodeId, idx, sub, (uint8_t*)&v, sizeof(v), timeoutMs);
}
bool CANopenModule::writeSDO_u32(uint8_t nodeId, uint16_t idx, uint8_t sub, uint32_t v, uint32_t timeoutMs) {
    return writeSDO(nodeId, idx, sub, (uint8_t*)&v, sizeof(v), timeoutMs);
}
bool CANopenModule::writeSDO_i32(uint8_t nodeId, uint16_t idx, uint8_t sub, int32_t v, uint32_t timeoutMs) {
    return writeSDO(nodeId, idx, sub, (uint8_t*)&v, sizeof(v), timeoutMs);
}

// SDO domain write — handles segmented transfer for arbitrary-length data.
// Uses the same _write_SDO helper which calls CO_SDOclientDownloadInitiate +
// CO_SDOclientDownloadBufWrite + CO_SDOclientDownload loop.  CANopenNode v4
// automatically switches to segmented mode when dataSize > 4 bytes.
bool CANopenModule::writeSDODomain(uint8_t nodeId, uint16_t index, uint8_t subIndex,
                                   const uint8_t* data, size_t dataSize,
                                   uint32_t* abortCode)
{
    if (abortCode) *abortCode = 0;
    if (CO == NULL || CO->SDOclient == NULL) {
        log_e("SDO client not initialized");
        return false;
    }
    // NOTE: intentionally NO isNodeReachable() check here. Domain transfers
    // (e.g. OTA firmware ~1 MB) take minutes; the slave stops pushing TPDOs
    // while busy writing flash, so its "seen recently" timestamp would go
    // stale and abort an in-flight transfer. The 2 s per-transaction SDO
    // timeout below already handles unresponsive nodes gracefully.
    if (s_sdoMutex && xSemaphoreTake(s_sdoMutex, pdMS_TO_TICKS(5000)) != pdTRUE) return false;

    log_i("Writing SDO domain: node 0x%02X idx 0x%04X sub 0x%02X size %u",
          nodeId, index, subIndex, (unsigned)dataSize);
    CO_SDO_abortCode_t ret = _write_SDO(CO->SDOclient, nodeId,
        index, subIndex, (uint8_t*)data, dataSize, /*timeoutMs=*/2000);

    if (s_sdoMutex) xSemaphoreGive(s_sdoMutex);
    if (abortCode) *abortCode = (uint32_t)ret;
    if (ret != CO_SDO_AB_NONE) {
        log_e("SDO domain write failed: node 0x%02X idx 0x%04X abort=0x%08lX",
              nodeId, index, (unsigned long)ret);
    }
    return (ret == CO_SDO_AB_NONE);
}

// ============================================================================
// Streaming SDO download — chunked transfer for large blobs (e.g. OTA)
// ============================================================================
//
// CANopenNode v4 supports refilling the SDO client FIFO between calls by
// passing bufferPartial=true. This lets us stream a multi-MB firmware image
// to a remote node in small chunks (4 KB), keeping the master's RAM
// footprint constant and independent of the total transfer size.
//
// The state machine of CO_SDOclient is driven exclusively by
// CO_SDOclientDownload(); it is NOT ticked by CO_process. Therefore we
// must keep calling it from this module until the chunk's data is fully
// queued and the client is parked in CO_SDO_RT_waitingResponse (i.e. the
// FIFO is empty and the next segment ACK from the server is awaited).
// ============================================================================

static bool                s_sdoStreamActive       = false;
static CO_SDOclient_t*     s_sdoStreamClient       = nullptr;
static uint32_t            s_sdoStreamTotalSize    = 0;
static uint32_t            s_sdoStreamBytesQueued  = 0;
static uint64_t            s_sdoStreamLastUs       = 0;
static uint32_t            s_sdoStreamLastLoggedKB = 0;

// Maximum time we will spin inside a single chunk call before giving up on
// the transfer. The loops below feed the loop task's 10 s watchdog, so this
// budget (and sdoDownloadEnd's) may exceed it without rebooting the master.
static constexpr uint32_t SDO_STREAM_CHUNK_BUDGET_MS = 10000;
// Per-call SDO timeout (passed to CO_SDOclientDownloadInitiate). Must be
// long enough to cover the slave's flash-write latency.
static constexpr uint16_t SDO_STREAM_TIMEOUT_MS      = 15000;

bool CANopenModule::sdoDownloadActive() { return s_sdoStreamActive; }

// Drive the SDO client state machine once per caller tick.
//
// In block download CO_SDOclientDownload() sends exactly ONE 7-byte segment
// per call and returns blockDownldInProgress with timerNext_us=0, i.e.
// "call me again immediately". Calling it once and sleeping a tick capped
// the transfer at 1 frame/ms (~7 KB/s). So burst: keep calling while it
// keeps sending, until it parks (waiting for the server's block ACK, TX
// queue full, FIFO < 7 bytes and needs a refill, or error).
//
// The burst is bounded by the CAN_TX_queue depth (32): past that CO_CANsend
// marks the buffer full and the client returns transmittBufferFull anyway.
// The "no progress" check catches the FIFO-needs-refill case, where the
// client returns blockDownldInProgress without sending.
static CO_SDO_return_t sdoStreamPump(bool bufferPartial,
                                     CO_SDO_abortCode_t* abortCode)
{
    uint64_t now  = esp_timer_get_time();
    uint32_t dtUs = (uint32_t)(now - s_sdoStreamLastUs);
    s_sdoStreamLastUs = now;
    // Clamp: a huge dt (first call) would advance internal timers too far.
    if (dtUs > 100000U) dtUs = 100000U;
    if (dtUs == 0)      dtUs = 1;

    CO_SDO_return_t r = CO_SDO_RT_waitingResponse;
    size_t sentBefore = 0, sentAfter = 0;
    for (int burst = 0; burst < 32; ++burst) {
        r = CO_SDOclientDownload(s_sdoStreamClient, dtUs, /*abort=*/false,
                                 bufferPartial, abortCode, &sentAfter, NULL);
        if (r != CO_SDO_RT_blockDownldInProgress || sentAfter == sentBefore)
            break;
        sentBefore = sentAfter;
        dtUs = 1;
    }
    return r;
}

bool CANopenModule::sdoDownloadBegin(uint8_t nodeId, uint16_t index,
                                     uint8_t subIndex, uint32_t totalSize)
{
    if (s_sdoStreamActive) {
        log_e("sdoDownloadBegin: another stream already active");
        return false;
    }
    if (CO == NULL || CO->SDOclient == NULL) {
        log_e("sdoDownloadBegin: SDO client not initialised");
        return false;
    }
    if (totalSize == 0) {
        log_e("sdoDownloadBegin: totalSize=0");
        return false;
    }

    // Hold the SDO mutex for the entire streaming session so other writes do
    // not interleave segments. Use a longer wait than the regular helpers.
    if (s_sdoMutex && xSemaphoreTake(s_sdoMutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
        log_e("sdoDownloadBegin: failed to take SDO mutex");
        return false;
    }

    s_sdoStreamClient = CO->SDOclient;
    CO_SDO_return_t r = CO_SDOclient_setup(s_sdoStreamClient,
        CO_CAN_ID_SDO_CLI + nodeId,
        CO_CAN_ID_SDO_SRV + nodeId, nodeId);
    if (r != CO_SDO_RT_ok_communicationEnd) {
        log_e("sdoDownloadBegin: CO_SDOclient_setup ret=%d", r);
        if (s_sdoMutex) xSemaphoreGive(s_sdoMutex);
        s_sdoStreamClient = nullptr;
        return false;
    }

    // Initiate with the full transfer size so the slave can call
    // esp_ota_begin(totalSize) before any data arrives.
    // Last argument enables BLOCK transfer (127 segments per ACK instead
    // of one ACK per 7-byte segment) — critical for OTA throughput.
    r = CO_SDOclientDownloadInitiate(s_sdoStreamClient, index, subIndex,
                                     totalSize, SDO_STREAM_TIMEOUT_MS, true);
    if (r != CO_SDO_RT_ok_communicationEnd) {
        log_e("sdoDownloadBegin: CO_SDOclientDownloadInitiate ret=%d", r);
        if (s_sdoMutex) xSemaphoreGive(s_sdoMutex);
        s_sdoStreamClient = nullptr;
        return false;
    }

    s_sdoStreamTotalSize    = totalSize;
    s_sdoStreamBytesQueued  = 0;
    s_sdoStreamLastUs       = esp_timer_get_time();
    s_sdoStreamLastLoggedKB = 0;
    s_sdoStreamActive       = true;

    log_i("sdoDownloadBegin: node 0x%02X idx 0x%04X sub 0x%02X total=%u",
          nodeId, index, subIndex, (unsigned)totalSize);
    return true;
}

bool CANopenModule::sdoDownloadChunk(const uint8_t* data, size_t count)
{
    if (!s_sdoStreamActive || s_sdoStreamClient == nullptr) {
        log_e("sdoDownloadChunk: no active stream");
        return false;
    }
    if (data == nullptr || count == 0) 
    {
        log_e("sdoDownloadChunk: invalid data/count");
        return true;
    }

    // bufferPartial is true while more chunks may follow. The very last
    // byte of the very last chunk is finalised in sdoDownloadEnd() with
    // bufferPartial=false, so we always pass true here.
    const bool bufferPartial = true;

    size_t   offset       = 0;
    uint32_t deadlineMs   = (uint32_t)(esp_timer_get_time() / 1000ULL)
                            + SDO_STREAM_CHUNK_BUDGET_MS;

    while (offset < count) {
        // Refill the FIFO with whatever fits.
        size_t nWritten = CO_SDOclientDownloadBufWrite(s_sdoStreamClient,
                                                       data + offset,
                                                       count - offset);
        offset += nWritten;

        // Drive the state machine to drain over CAN.
        CO_SDO_abortCode_t abortCode = CO_SDO_AB_NONE;
        CO_SDO_return_t r = sdoStreamPump(bufferPartial, &abortCode);
        if (r < 0) {
            log_e("sdoDownloadChunk(fill): node 0x%02X ret=%d abort=0x%08lX queued %u/%u of chunk (totalQueued=%u)",
                  s_sdoStreamClient ? (unsigned)s_sdoStreamClient->nodeIDOfTheSDOServer : 0u,
                  r, (unsigned long)abortCode, // ABORTCODE: -10 = endedWithServerAbort
                  (unsigned)offset, (unsigned)count,
                  (unsigned)s_sdoStreamBytesQueued);
            sdoDownloadAbort();
            return false;
        }

        // Watchdog: bail out if we have spent too long inside this call.
        // (Chunk is partially queued; caller will not retry — treat as fail.)
        uint32_t nowMs = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if ((int32_t)(nowMs - deadlineMs) > 0) {
            log_e("sdoDownloadChunk: budget %ums exceeded after %u/%u bytes (totalQueued=%u, last ret=%d)",
                  (unsigned)SDO_STREAM_CHUNK_BUDGET_MS,
                  (unsigned)offset, (unsigned)count,
                  (unsigned)s_sdoStreamBytesQueued, r);
            sdoDownloadAbort();
            return false;
        }

        // Yield UNCONDITIONALLY every iteration: the pump has either filled
        // the TX queue or is waiting on the slave, and running hot at
        // priority-1 (Arduino loopTask) would starve IDLE and trip its WDT.
        // TWAI_ctrl drains ~4 frames per tick at 500 kbit/s, so one tick is
        // exactly the refill cadence.
        esp_task_wdt_reset();
        vTaskDelay(1);
    }

    // All bytes from this chunk are now in the FIFO. Keep ticking the
    // state machine until it parks in waitingResponse (1) — i.e. the FIFO
    // has been drained over CAN and we are waiting on the server's ACK —
    // OR until it returns blockDownldInProgress (3), meaning the FIFO is
    // nearly empty (< 7 bytes) and the client wants a refill. Since this
    // is a chunk boundary, a refill will come from the next
    // sdoDownloadChunk() call or sdoDownloadEnd().
    for (;;) {
        CO_SDO_abortCode_t abortCode = CO_SDO_AB_NONE;
        CO_SDO_return_t r = sdoStreamPump(bufferPartial, &abortCode);
        if (r < 0) {
            log_e("sdoDownloadChunk(drain): ret=%d abort=0x%08lX totalQueued=%u",
                  r, (unsigned long)abortCode,
                  (unsigned)s_sdoStreamBytesQueued);
            sdoDownloadAbort();
            return false;
        }
        // waitingResponse (1): waiting on server block ACK — chunk is done.
        if (r == CO_SDO_RT_waitingResponse) break;
        // blockDownldInProgress (3): FIFO < 7 bytes, client wants refill.
        // All data for this chunk has been transmitted; exit and let the
        // next sdoDownloadChunk() provide more bytes.
        if (r == CO_SDO_RT_blockDownldInProgress) break;

        uint32_t nowMs = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if ((int32_t)(nowMs - deadlineMs) > 0) {
            break;
        }
        esp_task_wdt_reset();
        vTaskDelay(1);
    }

    s_sdoStreamBytesQueued += count;

    // Throttled progress log so we can see the master pumping segments
    // without flooding the UART (which would itself starve the CO task).
    uint32_t curKB = s_sdoStreamBytesQueued / 1024U;
    if (curKB >= s_sdoStreamLastLoggedKB + 16U) {
        log_i("sdoDownloadChunk: queued %u / %u bytes (%u KB)",
              (unsigned)s_sdoStreamBytesQueued,
              (unsigned)s_sdoStreamTotalSize,
              (unsigned)curKB);
        s_sdoStreamLastLoggedKB = curKB;
    }
    return true;
}

bool CANopenModule::sdoDownloadEnd()
{
    if (!s_sdoStreamActive || s_sdoStreamClient == nullptr) {
        log_e("sdoDownloadEnd: no active stream");
        return false;
    }

    // Final pass with bufferPartial=false to finalise the transfer.
    // The state machine may still need to push remaining FIFO contents
    // and wait for the server's final ACK before returning
    // CO_SDO_RT_ok_communicationEnd (0).
    uint32_t deadlineMs = (uint32_t)(esp_timer_get_time() / 1000ULL)
                          + (uint32_t)SDO_STREAM_TIMEOUT_MS + 2000U;
    CO_SDO_return_t r;
    for (;;) {
        CO_SDO_abortCode_t abortCode = CO_SDO_AB_NONE;
        r = sdoStreamPump(/*bufferPartial=*/false, &abortCode);
        if (r < 0) {
            log_e("sdoDownloadEnd: ret=%d abort=0x%08lX",
                  r, (unsigned long)abortCode);
            sdoDownloadAbort();
            return false;
        }
        if (r == CO_SDO_RT_ok_communicationEnd) break;

        uint32_t nowMs = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if ((int32_t)(nowMs - deadlineMs) > 0) {
            log_e("sdoDownloadEnd: timeout waiting for completion");
            sdoDownloadAbort();
            return false;
        }
        // vTaskDelay(1), not taskYIELD: this loop can spin for hundreds
        // of ms waiting on the slave's final block ACK; starving IDLE
        // would trip the IDLE WDT and panic. The deadline (17 s) exceeds
        // the loop task's 10 s watchdog, so feed it too.
        esp_task_wdt_reset();
        vTaskDelay(1);
    }

    CO_SDOclientClose(s_sdoStreamClient);
    s_sdoStreamActive = false;
    s_sdoStreamClient = nullptr;
    if (s_sdoMutex) xSemaphoreGive(s_sdoMutex);
    log_i("sdoDownloadEnd: stream complete (%u bytes)",
          (unsigned)s_sdoStreamBytesQueued);
    return true;
}

void CANopenModule::sdoDownloadAbort()
{
    if (!s_sdoStreamActive || s_sdoStreamClient == nullptr) return;

    // Best-effort abort: tell the server, ignore errors.
    CO_SDO_abortCode_t abortCode = CO_SDO_AB_GENERAL;
    (void)CO_SDOclientDownload(s_sdoStreamClient, 1000,
                               /*abort=*/true, false,
                               &abortCode, NULL, NULL);
    CO_SDOclientClose(s_sdoStreamClient);
    s_sdoStreamActive = false;
    s_sdoStreamClient = nullptr;
    if (s_sdoMutex) xSemaphoreGive(s_sdoMutex);
    log_i("sdoDownloadAbort: stream aborted after %u bytes",
          (unsigned)s_sdoStreamBytesQueued);
}

// ============================================================================
// LED panel display — OD extension for 0x2A00 (slave side, DOCS/LED_PANEL_DISPLAY.md)
//
// The SDO server calls the write function with stream->dataLength still 0 while more
// data follows (the transfer outgrew its buffer) and with the full length on the last
// call. The text is collected here and handed to LedPanel, which parses it in its own
// loop: nothing slow runs in the CANopen task.
// ============================================================================
#ifdef LEDPANEL_CONTROLLER
static OD_extension_t s_displayJsonExt;
static char           s_displayJsonBuf[LedPanel::JSON_MAX];
static size_t         s_displayJsonLen = 0;

static ODR_t onDisplayJsonWrite(OD_stream_t* stream, const void* buf,
                                OD_size_t count, OD_size_t* countWritten) {
    if (stream->dataOffset == 0) s_displayJsonLen = 0;      // a new transfer
    if (s_displayJsonLen + count > sizeof(s_displayJsonBuf)) {
        s_displayJsonLen = 0;
        return ODR_DATA_LONG;                                // abort 0x06070012
    }
    memcpy(s_displayJsonBuf + s_displayJsonLen, buf, count);
    s_displayJsonLen += count;
    stream->dataOffset += count;
    *countWritten = count;
    if (stream->dataLength == 0 || stream->dataOffset < stream->dataLength)
        return ODR_PARTIAL;                                  // more segments follow
    bool queued = LedPanel::enqueueJson(s_displayJsonBuf, s_displayJsonLen);
    s_displayJsonLen = 0;
    return queued ? ODR_OK : ODR_DATA_DEV_STATE;             // abort 0x08000022: queue full
}
#endif

// ============================================================================
// LED pixel data — OD extension for SDO segmented/block transfer (slave side)
//
// The writes to 0x2210..0x2212 below draw at once, past the mode object. They set
// the mode (0x2200) to "custom" so that a following "off" or "fill" counts as a
// change in syncRpdoToModules_slave(), also with the values it had before.
// ============================================================================
#ifdef LED_CONTROLLER
#define LED_PIXEL_BUF_MAX  (3 * 256)  // 256 pixels max (RGB)
static OD_extension_t s_ledPixelExt;
static uint8_t        s_ledPixelBuffer[LED_PIXEL_BUF_MAX];
static size_t         s_ledPixelBytesReceived = 0;

static ODR_t onLedPixelWrite(OD_stream_t* stream, const void* buf,
                             OD_size_t count, OD_size_t* countWritten) {
    if (s_ledPixelBytesReceived + count > sizeof(s_ledPixelBuffer)) {
        s_ledPixelBytesReceived = 0;
        return ODR_OUT_OF_MEM;
    }
    memcpy(s_ledPixelBuffer + s_ledPixelBytesReceived, buf, count);
    s_ledPixelBytesReceived += count;
    *countWritten = count;

    // If this was the last segment, apply to the LED strip
    if (stream->dataOffset + count >= stream->dataLength) {
        uint16_t pixelCount = s_ledPixelBytesReceived / 3;
        LedController::setPixels(s_ledPixelBuffer, pixelCount);
        OD_RAM.x2200_led_array_mode = LedController::LED_MODE_CUSTOM;
        s_ledPixelBytesReceived = 0;
    }
    return ODR_OK;
}

// 0x2211 — LED_SINGLE_PIXEL: 5-byte payload {u16 index, u8 r, u8 g, u8 b}.
// Each complete write drives one LED at the given index, leaving the rest
// of the strip untouched.  Atomic small write — no buffering needed.
static OD_extension_t s_ledSinglePixelExt;
static uint8_t        s_ledSinglePixelBuf[5];
static size_t         s_ledSinglePixelBytes = 0;

static ODR_t onLedSinglePixelWrite(OD_stream_t* stream, const void* buf,
                                   OD_size_t count, OD_size_t* countWritten) {
    if (s_ledSinglePixelBytes + count > sizeof(s_ledSinglePixelBuf)) {
        s_ledSinglePixelBytes = 0;
        return ODR_OUT_OF_MEM;
    }
    memcpy(s_ledSinglePixelBuf + s_ledSinglePixelBytes, buf, count);
    s_ledSinglePixelBytes += count;
    *countWritten = count;
    if (stream->dataOffset + count >= stream->dataLength) {
        uint16_t index = (uint16_t)s_ledSinglePixelBuf[0] |
                         ((uint16_t)s_ledSinglePixelBuf[1] << 8);
        uint8_t r = s_ledSinglePixelBuf[2];
        uint8_t g = s_ledSinglePixelBuf[3];
        uint8_t b = s_ledSinglePixelBuf[4];
        LedController::setSingle(index, r, g, b);
        OD_RAM.x2200_led_array_mode = LedController::LED_MODE_CUSTOM;
        s_ledSinglePixelBytes = 0;
    }
    return ODR_OK;
}

// 0x2212 — LED_SHAPE: 5-byte payload {u8 shape, u8 radius, u8 r, u8 g, u8 b}.
// shape: 0 = rings → LedController::drawRings(radius, r, g, b)
//        1 = circle → LedController::drawCircle(radius, r, g, b)
static OD_extension_t s_ledShapeExt;
static uint8_t        s_ledShapeBuf[5];
static size_t         s_ledShapeBytes = 0;

static ODR_t onLedShapeWrite(OD_stream_t* stream, const void* buf,
                             OD_size_t count, OD_size_t* countWritten) {
    if (s_ledShapeBytes + count > sizeof(s_ledShapeBuf)) {
        s_ledShapeBytes = 0;
        return ODR_OUT_OF_MEM;
    }
    memcpy(s_ledShapeBuf + s_ledShapeBytes, buf, count);
    s_ledShapeBytes += count;
    *countWritten = count;
    if (stream->dataOffset + count >= stream->dataLength) {
        uint8_t shape  = s_ledShapeBuf[0];
        uint8_t radius = s_ledShapeBuf[1];
        uint8_t r      = s_ledShapeBuf[2];
        uint8_t g      = s_ledShapeBuf[3];
        uint8_t b      = s_ledShapeBuf[4];
        if (shape == 1) LedController::drawCircle(radius, r, g, b);
        else            LedController::drawRings(radius, r, g, b);
        OD_RAM.x2200_led_array_mode = LedController::LED_MODE_CUSTOM;
        s_ledShapeBytes = 0;
    }
    return ODR_OK;
}
#endif // LED_CONTROLLER

// ============================================================================
// Galvo arbitrary points — OD extension for SDO domain transfer (slave side)
// Mirrors the LED pixel pattern: the master streams a packed byte buffer to
// 0x2610 (GALVO_POINTS_DATA); we reassemble it, parse the header + point list,
// and start an arbitrary-point scan. Wire format:
//   GalvoPointsHeader { u8 trigger_mode, u16 point_count }   (packed, 3 bytes)
//   point_count x ArbitraryScanPoint { u16 x, u16 y, u32 dwell_us }  (8 bytes)
// ============================================================================
#ifdef GALVO_CONTROLLER
#define GALVO_POINTS_BUF_MAX (sizeof(GalvoPointsHeader) + \
                              SCANNER_MAX_ARBITRARY_POINTS * sizeof(ArbitraryScanPoint))
static OD_extension_t s_galvoPointsExt;
static uint8_t        s_galvoPointsBuffer[GALVO_POINTS_BUF_MAX];
static size_t         s_galvoPointsBytesReceived = 0;

static ODR_t onGalvoPointsWrite(OD_stream_t* stream, const void* buf,
                                OD_size_t count, OD_size_t* countWritten) {
    if (s_galvoPointsBytesReceived + count > sizeof(s_galvoPointsBuffer)) {
        s_galvoPointsBytesReceived = 0;
        return ODR_OUT_OF_MEM;
    }
    memcpy(s_galvoPointsBuffer + s_galvoPointsBytesReceived, buf, count);
    s_galvoPointsBytesReceived += count;
    *countWritten = count;

    // Not the last segment yet — keep buffering.
    if (stream->dataOffset + count < stream->dataLength) {
        return ODR_OK;
    }

    // Final segment: parse and launch. Reset the accumulator first so a
    // malformed transfer can't wedge the next one.
    size_t total = s_galvoPointsBytesReceived;
    s_galvoPointsBytesReceived = 0;

    if (total < sizeof(GalvoPointsHeader)) {
        log_w("Galvo points: short transfer (%u bytes)", (unsigned)total);
        return ODR_OK;
    }
    GalvoPointsHeader hdr;
    memcpy(&hdr, s_galvoPointsBuffer, sizeof(hdr));
    uint16_t n = hdr.point_count;
    size_t expected = sizeof(GalvoPointsHeader) + (size_t)n * sizeof(ArbitraryScanPoint);
    if (n == 0 || n > SCANNER_MAX_ARBITRARY_POINTS || total < expected) {
        log_w("Galvo points: bad transfer count=%u total=%u expected=%u",
              (unsigned)n, (unsigned)total, (unsigned)expected);
        return ODR_OK;
    }

    // Used in place (packed struct, no alignment needed) to keep this task's stack small
    ArbitraryScanPoint* points = (ArbitraryScanPoint*)(s_galvoPointsBuffer + sizeof(GalvoPointsHeader));
    log_i("Galvo points received: %u points, trigger_mode=%u",
          (unsigned)n, (unsigned)hdr.trigger_mode);

    if (GalvoController::setArbitraryPoints(points, n)) {
        GalvoController::setScanMode(SCAN_MODE_ARBITRARY);
        GalvoController::setTriggerMode((TriggerMode)hdr.trigger_mode);
        GalvoController::start();
    } else {
        log_w("Galvo points: setArbitraryPoints failed");
    }
    return ODR_OK;
}
#endif // GALVO_CONTROLLER

// ============================================================================
// CO_main task — CANopenNode init + main processing loop
// (Preserved structure from MWE, parametrised by runtimeConfig.canNodeId)
// ============================================================================
// Populate the read-only SYSTEM OD strings (0x2500 fw version, 0x2501 image
// name, 0x2508 build timestamp, 0x2509 MAC) and derive the CANopen identity serial number from the
// factory MAC. Called once at startup before CO_LSSinit() reads x1018. The MAC
// makes x1018:4 (serialNumber) globally unique — a prerequisite for any future
// LSS-based node-id assignment — and lets the master report each node's MAC in
// the bus scan.
static void populateSystemOD()
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    snprintf(OD_RAM.x2500_firmware_version_string,
             sizeof(OD_RAM.x2500_firmware_version_string), "%s", UC2_FW_VERSION);
    snprintf(OD_RAM.x2501_board_name, sizeof(OD_RAM.x2501_board_name), "%s", UC2_FW_IMAGE);
    snprintf(OD_RAM.x2508_build_timestamp,
             sizeof(OD_RAM.x2508_build_timestamp), "%s %s", __DATE__, __TIME__);
    snprintf(OD_RAM.x2509_mac_address, sizeof(OD_RAM.x2509_mac_address),
             "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    // Lower 32 bits of the MAC → unique CANopen serial number (x1018:4).
    OD_PERSIST_COMM.x1018_identity.serialNumber =
        ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) |
        ((uint32_t)mac[4] << 8)  |  (uint32_t)mac[5];

    log_i("System OD: fw='%s' image='%s' build='%s' mac=%s serial=0x%08lX",
          OD_RAM.x2500_firmware_version_string, OD_RAM.x2501_board_name,
          OD_RAM.x2508_build_timestamp,
          OD_RAM.x2509_mac_address,
          (unsigned long)OD_PERSIST_COMM.x1018_identity.serialNumber);
}

void CANopenModule::CO_main_task(void* arg)
{
    CO_NMT_reset_cmd_t reset = CO_RESET_NOT;
    uint32_t heapMemoryUsed;
    void* CANptr = NULL;
    uint8_t pendingNodeId = runtimeConfig.canNodeId;
    uint8_t activeNodeId  = runtimeConfig.canNodeId;
    uint16_t pendingBitRate = 500;

    // Allocate CANopenNode objects
    CO_config_t* config_ptr = NULL;
    CO = CO_new(config_ptr, &heapMemoryUsed);
    if (CO == NULL) {
        log_e("CO_new failed — out of memory");
        vTaskDelete(NULL);
        return;
    }
    log_i("Allocated %lu bytes for CANopen objects", (unsigned long)heapMemoryUsed);

    // Fill in fw-version / build-timestamp / MAC OD strings and the MAC-derived
    // identity serial before LSS init (below) reads x1018.
    populateSystemOD();

    // Subtasks are started once here and idle safely via CANnormal guard during
    // any subsequent CO_RESET_COMM re-init cycle.
    xTaskCreatePinnedToCore(CO_tmr_task,      "CO_TMR", 4096, NULL,
                            CANOPEN_TMR_TASK_PRIO, NULL, tskNO_AFFINITY);
    xTaskCreatePinnedToCore(CO_interrupt_task, "CO_INT", 4096, NULL,
                            CANOPEN_INT_TASK_PRIO, NULL, tskNO_AFFINITY);

    while (reset != CO_RESET_APP) {
        // Re-read node ID on every comm reset so a live update (via s_requestedReset)
        // takes effect without esp_restart().
        pendingNodeId = runtimeConfig.canNodeId;
        activeNodeId  = pendingNodeId;
        log_i("Communication reset (node-id=%d)...", activeNodeId);

        CO->CANmodule->CANnormal = false;
        CO_CANsetConfigurationMode((void*)&CANptr);
        CO_CANmodule_disable(CO->CANmodule);

        // Init CAN
        CO_ReturnError_t err = CO_CANinit(CO, CANptr, pendingBitRate);
        if (err != CO_ERROR_NO) {
            log_e("CO_CANinit failed: %d", err);
            vTaskDelete(NULL);
            return;
        }

        // Init LSS
        CO_LSS_address_t lssAddress = { .identity = {
            .vendorID       = OD_PERSIST_COMM.x1018_identity.vendor_ID,
            .productCode    = OD_PERSIST_COMM.x1018_identity.productCode,
            .revisionNumber = OD_PERSIST_COMM.x1018_identity.revisionNumber,
            .serialNumber   = OD_PERSIST_COMM.x1018_identity.serialNumber
        }};
        err = CO_LSSinit(CO, &lssAddress, &pendingNodeId, &pendingBitRate);
        if (err != CO_ERROR_NO) {
            log_e("CO_LSSinit failed: %d", err);
            vTaskDelete(NULL);
            return;
        }

        activeNodeId = pendingNodeId;
        // If LSS overrode the configured node-id (bus conflict), persist the
        // new value to runtimeConfig + NVS so subsequent boots keep it.
        if (activeNodeId != runtimeConfig.canNodeId) {
            ESP_LOGW(TAG_CO, "LSS reassigned node-id %u -> %u (saved to NVS)",
                     (unsigned)runtimeConfig.canNodeId, (unsigned)activeNodeId);
            runtimeConfig.canNodeId = activeNodeId;
            NVSConfig::saveConfig();
        }
        uint32_t errInfo = 0;

        // Init CANopen
        err = CO_CANopenInit(CO, NULL, NULL, OD, OD_STATUS_BITS,
            static_cast<CO_NMT_control_t>(NMT_CONTROL),
            FIRST_HB_TIME, SDO_SRV_TIMEOUT_TIME, SDO_CLI_TIMEOUT_TIME,
            SDO_CLI_BLOCK, activeNodeId, &errInfo);
        if (err != CO_ERROR_NO && err != CO_ERROR_NODE_ID_UNCONFIGURED_LSS) {
            log_e("CO_CANopenInit failed: %d (OD entry 0x%lX)",
                     err, (unsigned long)errInfo);
            vTaskDelete(NULL);
            return;
        }

        // RPDO1-4 (TPDO1 of nodes 10-13) fill the master's slots in 0x2001/0x2004/
        // 0x2016. A satellite publishes its OWN values in the same slots, so leaving
        // them on lets another motor's position, running and homing state overwrite
        // them and go out in this node's TPDO1 and SDO replies.
        if (runtimeConfig.isSlave()) {
            OD_PERSIST_COMM.x1400_RPDOCommunicationParameter.COB_IDUsedByRPDO |= 0x80000000u;
            OD_PERSIST_COMM.x1401_RPDOCommunicationParameter.COB_IDUsedByRPDO |= 0x80000000u;
            OD_PERSIST_COMM.x1402_RPDOCommunicationParameter.COB_IDUsedByRPDO |= 0x80000000u;
            OD_PERSIST_COMM.x1403_RPDOCommunicationParameter.COB_IDUsedByRPDO |= 0x80000000u;
        }

        // Init PDOs
        err = CO_CANopenInitPDO(CO, CO->em, OD, activeNodeId, &errInfo);
        if (err != CO_ERROR_NO) {
            log_e("PDO init failed: %d (OD entry 0x%lX)",
                     err, (unsigned long)errInfo);
            vTaskDelete(NULL);
            return;
        }

#if (CO_CONFIG_EM) & CO_CONFIG_EM_CONSUMER
        // Master converts inbound axis-fault EMCY (from motor slaves) into
        // {"axisEvent":...} JSON on the host serial channel (design v2, WP5).
        if (runtimeConfig.isMaster()) {
            CO_EM_initCallbackRx(CO->em, axisEmcyRxCallback);
        }
#endif

        // Register OD extensions for domain entries (slave side)
#ifdef LED_CONTROLLER
        {
            OD_entry_t* entry = OD_find(OD, UC2_OD::LED_PIXEL_DATA);
            if (entry) {
                s_ledPixelExt.object = nullptr;
                s_ledPixelExt.read   = nullptr;
                s_ledPixelExt.write  = onLedPixelWrite;
                OD_extension_init(entry, &s_ledPixelExt);
                log_i("LED pixel data OD extension registered (0x2210)");
            }
            OD_entry_t* singleEntry = OD_find(OD, UC2_OD::LED_SINGLE_PIXEL);
            if (singleEntry) {
                s_ledSinglePixelExt.object = nullptr;
                s_ledSinglePixelExt.read   = nullptr;
                s_ledSinglePixelExt.write  = onLedSinglePixelWrite;
                OD_extension_init(singleEntry, &s_ledSinglePixelExt);
                log_i("LED single pixel OD extension registered (0x2211)");
            }
            OD_entry_t* shapeEntry = OD_find(OD, UC2_OD::LED_SHAPE);
            if (shapeEntry) {
                s_ledShapeExt.object = nullptr;
                s_ledShapeExt.read   = nullptr;
                s_ledShapeExt.write  = onLedShapeWrite;
                OD_extension_init(shapeEntry, &s_ledShapeExt);
                log_i("LED shape OD extension registered (0x2212)");
            }
        }
#endif

#ifdef LEDPANEL_CONTROLLER
        {
            OD_entry_t* entry = OD_find(OD, UC2_OD::DISPLAY_JSON);
            if (entry) {
                s_displayJsonExt.object = nullptr;
                s_displayJsonExt.read   = nullptr;
                s_displayJsonExt.write  = onDisplayJsonWrite;
                OD_extension_init(entry, &s_displayJsonExt);
                log_i("LED panel display OD extension registered (0x2A00)");
            }
        }
#endif

#ifdef GALVO_CONTROLLER
        {
            OD_entry_t* gpEntry = OD_find(OD, UC2_OD::GALVO_POINTS_DATA);
            if (gpEntry) {
                s_galvoPointsExt.object = nullptr;
                s_galvoPointsExt.read   = nullptr;
                s_galvoPointsExt.write  = onGalvoPointsWrite;
                OD_extension_init(gpEntry, &s_galvoPointsExt);
                log_i("Galvo points OD extension registered (0x2610)");
            }
        }
#endif

        // Register OTA OD extensions (slave receiver — opt out via CANOPEN_OTA_NO_RECEIVER)
#ifndef CANOPEN_OTA_NO_RECEIVER
        CanOpenOTA::registerOdExtensions();
#endif

        // Enter normal mode — subtasks resume processing via CANnormal guard
        CO_CANsetNormalMode(CO->CANmodule);
        reset = CO_RESET_NOT;

        log_i("*** CANopenNode running - node-id %d ***", activeNodeId);
        // One-shot dump of the effective SDO configuration so we can verify
        // at boot whether BLOCK transfer is actually compiled in (a common
        // failure mode is editing CO_driver_target.h but the library .c
        // files not getting recompiled by PlatformIO incremental builds).
        log_i("SDO cfg: CLI=0x%04X (BLOCK=%d) CLI_BUF=%d  "
            "SRV=0x%04X (BLOCK=%d) SRV_BUF=%d  CRC16=0x%02X",
            (unsigned)CO_CONFIG_SDO_CLI,
            ((CO_CONFIG_SDO_CLI) & CO_CONFIG_SDO_CLI_BLOCK) ? 1 : 0,
            (int)CO_CONFIG_SDO_CLI_BUFFER_SIZE,
            (unsigned)CO_CONFIG_SDO_SRV,
            ((CO_CONFIG_SDO_SRV) & CO_CONFIG_SDO_SRV_BLOCK) ? 1 : 0,
            (int)CO_CONFIG_SDO_SRV_BUFFER_SIZE,
            (unsigned)CO_CONFIG_CRC16);

        while (reset == CO_RESET_NOT) {
            if (s_requestedReset != CO_RESET_NOT) {
                reset = s_requestedReset;
                s_requestedReset = CO_RESET_NOT;
                break;
            }
            reset = CO_process(CO, false, 1000, NULL);
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }

    CO_CANsetConfigurationMode((void*)&CANptr);
    CO_delete(CO);
    log_i("CANopenNode finished");
    vTaskDelete(NULL);
}

// ============================================================================
// /can_get — returns node ID, NMT state, TWAI health
// ============================================================================
cJSON* CANopenModule::get(cJSON* /*doc*/)
{
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "nodeId", runtimeConfig.canNodeId);
    cJSON_AddNumberToObject(resp, "canRole", (int)runtimeConfig.canRole);

    if (CO != nullptr && CO->NMT != nullptr) {
        uint8_t nmtState = CO->NMT->operatingState;
        cJSON_AddNumberToObject(resp, "nmtState", nmtState);
        const char* stateStr = "unknown";
        switch (nmtState) {
            case CO_NMT_INITIALIZING:    stateStr = "INITIALIZING"; break;
            case CO_NMT_PRE_OPERATIONAL: stateStr = "PRE-OPERATIONAL"; break;
            case CO_NMT_OPERATIONAL:     stateStr = "OPERATIONAL"; break;
            case CO_NMT_STOPPED:         stateStr = "STOPPED"; break;
        }
        cJSON_AddStringToObject(resp, "nmtStateStr", stateStr);
    }

    // TWAI bus health
    twai_status_info_t status;
    if (twai_get_status_info(&status) == ESP_OK) {
        cJSON* bus = cJSON_CreateObject();
        cJSON_AddNumberToObject(bus, "txErr", status.tx_error_counter);
        cJSON_AddNumberToObject(bus, "rxErr", status.rx_error_counter);
        cJSON_AddNumberToObject(bus, "txFailed", status.tx_failed_count);
        cJSON_AddNumberToObject(bus, "busOffCount", status.bus_error_count);
        const char* stateStr = "unknown";
        switch (status.state) {
            case TWAI_STATE_STOPPED:   stateStr = "stopped"; break;
            case TWAI_STATE_RUNNING:   stateStr = "running"; break;
            case TWAI_STATE_BUS_OFF:   stateStr = "bus_off"; break;
            case TWAI_STATE_RECOVERING: stateStr = "recovering"; break;
        }
        cJSON_AddStringToObject(bus, "state", stateStr);
        cJSON_AddItemToObject(resp, "bus", bus);
    }
    return resp;
}

// Read a VISIBLE_STRING OD entry (sub 0) from a remote node into a NUL-terminated
// buffer. Returns true on success. Used by the bus scan to fetch each slave's
// build timestamp (0x2508), firmware version (0x2500), image (0x2501) and MAC (0x2509).
bool CANopenModule::readNodeString(uint8_t nodeId, uint16_t index, char* out, size_t outSize)
{
    if (!out || outSize == 0) return false;
    out[0] = '\0';
    uint8_t buf[64];   // fits the widest identity string (0x2500, 64 bytes)
    size_t  readSize = 0;
    if (!CANopenModule::readSDO(nodeId, index, 0x00, buf, sizeof(buf), &readSize))
        return false;
    if (readSize >= outSize) readSize = outSize - 1;
    memcpy(out, buf, readSize);
    out[readSize] = '\0';
    return true;
}

// ============================================================================
// /can_act — set node ID, persists to NVS; also handles bus scan + remote
// reboot for backward compatibility with the pre-CANopen Python client.
// ----------------------------------------------------------------------------
//   {"task":"/can_act", "nodeId": 10, "canMotorAxis": 1}  — local config
//   {"task":"/can_act", "scan": true, "qid": <n>}          — enumerate REMOTE
//                                                            routes + probe
//                                                            (reports build/mac)
//   {"task":"/can_act", "restart": <nodeId>}               — 0 = self,
//                                                            else SDO 0x2507=1
//   {"task":"/can_act", "setRemoteNodeId": <newId>,        — reassign a remote
//                       "target": <curId>, "expectMac": "AA:.."}  node's CAN id
//   {"task":"/can_act", "setRemoteNodeId": <newId>,        — reassign by MAC
//                       "byMac": "AA:BB:CC:DD:EE:FF"}          (master finds it)
// ============================================================================
cJSON* CANopenModule::act(cJSON* doc)
{
    cJSON* resp = cJSON_CreateObject();

    // ----- generic SDO read/write bridge (master) -----
    // Lets the host read/write any slave OD entry by index/sub. Used by the
    // UC2-REST axis feedback layer (design v2, WP9) to reach the AXIS block
    // (0x2040+), but works for any manufacturer OD entry.
    //   write: {"task":"/can_act","sdo":{"node":11,"index":8258,"sub":1,
    //           "op":"w","type":"i32","value":123}}
    //   read : {"task":"/can_act","sdo":{"node":11,"index":8256,"sub":1,
    //           "op":"r","type":"i32"}}  -> {"status":"ok","value":..,"node":11}
    // type ∈ {u8,u16,u32,i32}. index/sub/value are decimal ints on the wire.
    cJSON* sdoItem = cJSON_GetObjectItem(doc, "sdo");
    if (sdoItem && cJSON_IsObject(sdoItem)) {
        cJSON* jNode  = cJSON_GetObjectItem(sdoItem, "node");
        cJSON* jIndex = cJSON_GetObjectItem(sdoItem, "index");
        cJSON* jSub   = cJSON_GetObjectItem(sdoItem, "sub");
        cJSON* jOp    = cJSON_GetObjectItem(sdoItem, "op");
        cJSON* jType  = cJSON_GetObjectItem(sdoItem, "type");
        if (!cJSON_IsNumber(jNode) || !cJSON_IsNumber(jIndex) || !cJSON_IsNumber(jSub)) {
            cJSON_AddStringToObject(resp, "status", "error");
            cJSON_AddStringToObject(resp, "error", "sdo needs node/index/sub");
            return resp;
        }
        uint8_t  node = (uint8_t)jNode->valueint;
        uint16_t idx  = (uint16_t)jIndex->valueint;
        uint8_t  sub  = (uint8_t)jSub->valueint;
        const char* type = (jType && jType->valuestring) ? jType->valuestring : "i32";
        bool isWrite = (jOp && jOp->valuestring && jOp->valuestring[0] == 'w');

        if (isWrite) {
            cJSON* jVal = cJSON_GetObjectItem(sdoItem, "value");
            long v = cJSON_IsNumber(jVal) ? (long)jVal->valuedouble : 0;
            bool ok;
            if      (!strcmp(type, "u8"))  ok = writeSDO_u8 (node, idx, sub, (uint8_t)v);
            else if (!strcmp(type, "u16")) ok = writeSDO_u16(node, idx, sub, (uint16_t)v);
            else if (!strcmp(type, "u32")) ok = writeSDO_u32(node, idx, sub, (uint32_t)v);
            else                           ok = writeSDO_i32(node, idx, sub, (int32_t)v);
            cJSON_AddStringToObject(resp, "status", ok ? "ok" : "error");
        } else {
            uint8_t buf[8] = {0};
            size_t rd = 0;
            bool ok = readSDO(node, idx, sub, buf, sizeof(buf), &rd);
            if (ok) {
                int32_t val = 0;
                memcpy(&val, buf, rd < 4 ? rd : 4);
                cJSON_AddNumberToObject(resp, "value", val);
            }
            cJSON_AddStringToObject(resp, "status", ok ? "ok" : "error");
        }
        cJSON_AddNumberToObject(resp, "node", node);
        cJSON_AddNumberToObject(resp, "index", idx);
        cJSON_AddNumberToObject(resp, "sub", sub);
        return resp;
    }

    // ----- scan: enumerate REMOTE routes and probe each unique nodeId -----
    cJSON* scanItem = cJSON_GetObjectItem(doc, "scan");
    if (scanItem && (cJSON_IsTrue(scanItem) ||
                     (cJSON_IsNumber(scanItem) && scanItem->valueint != 0)))
    {
        cJSON* arr = cJSON_CreateArray();
        // Dedupe nodeIds; remember the first route-type we saw per node.
        struct Entry { uint8_t nodeId; UC2::RouteEntry::Type type; };
        Entry seen[16]; uint8_t nSeen = 0;
        static const UC2::RouteEntry::Type types[] = {
            UC2::RouteEntry::MOTOR, UC2::RouteEntry::LASER,
            UC2::RouteEntry::LED,   UC2::RouteEntry::GALVO,
            UC2::RouteEntry::HOME,  UC2::RouteEntry::DIN,
        };
        for (auto t : types) {
            for (uint8_t lid = 0; lid < 4; lid++) {
                const auto* r = UC2::RoutingTable::find(t, lid);
                if (!r || r->where != UC2::RouteEntry::REMOTE) continue;
                bool dup = false;
                for (uint8_t i = 0; i < nSeen; i++) {
                    if (seen[i].nodeId == r->nodeId) { dup = true; break; }
                }
                if (dup) continue;
                if (nSeen < (uint8_t)(sizeof(seen)/sizeof(seen[0]))) {
                    seen[nSeen++] = { r->nodeId, t };
                }
            }
        }
        // Always add the GPIO slave if its node-id is configured, even when
        // no DIN route is in the routing table (e.g. on masters that don't
        // expose digital_in routing yet).
        if (pinConfig.MASTER_GPIO_SLAVE_NODE_ID > 0) {
            uint8_t gpioNid = (uint8_t)pinConfig.MASTER_GPIO_SLAVE_NODE_ID;
            bool dup = false;
            for (uint8_t i = 0; i < nSeen; i++) {
                if (seen[i].nodeId == gpioNid) { dup = true; break; }
            }
            if (!dup && nSeen < (uint8_t)(sizeof(seen)/sizeof(seen[0]))) {
                seen[nSeen++] = { gpioNid, UC2::RouteEntry::DIN };
            }
        }
        // The PTZ keyboard bridge (UC2_canopen_bridge_ptz) is a *producer*, not
        // a route target, so it never appears in the routing table. List it
        // explicitly, like the GPIO slave above, so the host can discover it.
        // Its 1 s producer heartbeat (OD 0x1017) keeps it reachable while
        // powered. Tagged with a synthetic type so the switch below prints "ptz".
        static constexpr int8_t kPtzTypeTag = 100;
        if (pinConfig.MASTER_PTZ_NODE_ID > 0) {
            uint8_t ptzNid = (uint8_t)pinConfig.MASTER_PTZ_NODE_ID;
            bool dup = false;
            for (uint8_t i = 0; i < nSeen; i++)
                if (seen[i].nodeId == ptzNid) { dup = true; break; }
            if (!dup && nSeen < (uint8_t)(sizeof(seen)/sizeof(seen[0]))) {
                seen[nSeen++] = { ptzNid, (UC2::RouteEntry::Type)kPtzTypeTag };
            }
        }
        for (uint8_t i = 0; i < nSeen; i++) {
            cJSON* dev = cJSON_CreateObject();
            const char* tStr = "?";
            switch ((int)seen[i].type) {
                case UC2::RouteEntry::MOTOR: tStr = "motor"; break;
                case UC2::RouteEntry::LASER: tStr = "laser"; break;
                case UC2::RouteEntry::LED:   tStr = "led";   break;
                case UC2::RouteEntry::GALVO: tStr = "galvo"; break;
                case UC2::RouteEntry::HOME:  tStr = "home";  break;
                case UC2::RouteEntry::DIN:   tStr = "gpio";  break;
                case kPtzTypeTag:            tStr = "ptz";   break;
                default: break;
            }
            bool reachable = isNodeReachable(seen[i].nodeId);
            cJSON_AddNumberToObject(dev, "canId",         seen[i].nodeId);
            cJSON_AddNumberToObject(dev, "deviceType",    (int)seen[i].type);
            cJSON_AddStringToObject(dev, "deviceTypeStr", tStr);
            cJSON_AddNumberToObject(dev, "status",        reachable ? 0 : 1);
            cJSON_AddStringToObject(dev, "statusStr",
                                    reachable ? "idle" : "unreachable");
            // For reachable nodes, SDO-read their identity strings so the scan
            // reports firmware build date, version and MAC. Each read is guarded
            // by reachability already; absent nodes are skipped (no stall).
            if (reachable) {
                char tmp[64];
                if (readNodeString(seen[i].nodeId, UC2_OD::BUILD_TIMESTAMP, tmp, sizeof(tmp)))
                    cJSON_AddStringToObject(dev, "build", tmp);
                if (readNodeString(seen[i].nodeId, UC2_OD::FIRMWARE_VERSION_STRING, tmp, sizeof(tmp)))
                    cJSON_AddStringToObject(dev, "fwVersion", tmp);
                // Absent on nodes built before 0x2501 was exposed (SDO abort).
                if (readNodeString(seen[i].nodeId, UC2_OD::BOARD_NAME, tmp, sizeof(tmp)))
                    cJSON_AddStringToObject(dev, "fwImage", tmp);
                if (readNodeString(seen[i].nodeId, UC2_OD::MAC_ADDRESS, tmp, sizeof(tmp)))
                    cJSON_AddStringToObject(dev, "mac", tmp);
            }
            cJSON_AddItemToArray(arr, dev);
        }
        // The scan only SDO-probes remotes; report the master's own identity
        // (read locally from its OD) at the top level so the host sees it too.
        cJSON* master = cJSON_CreateObject();
        cJSON_AddNumberToObject(master, "canId",     runtimeConfig.canNodeId);
        cJSON_AddStringToObject(master, "build",     OD_RAM.x2508_build_timestamp);
        cJSON_AddStringToObject(master, "fwVersion", OD_RAM.x2500_firmware_version_string);
        cJSON_AddStringToObject(master, "fwImage",   OD_RAM.x2501_board_name);
        cJSON_AddStringToObject(master, "mac",       OD_RAM.x2509_mac_address);
        cJSON_AddItemToObject(resp, "master", master);

        // Discovery probe: SDO-read the MAC from a range of node-ids so nodes
        // without a route (LED panel 32, overview LED array 31, brand-new boards
        // for MAC-keyed provisioning) are listed and can be updated too.
        // On by default; {"scan":true,"probeRange":false} lists routed nodes
        // only, "from"/"to" narrow the range. Absent ids fast-fail
        // (canReachForSDO returns false for nodes that never announced
        // themselves; every node sends a 1 s heartbeat), so this only spends
        // real time on nodes that are physically present on the bus.
        uint8_t nProbed = 0;
        cJSON* probeItem = cJSON_GetObjectItem(doc, "probeRange");
        if (!probeItem || cJSON_IsTrue(probeItem) ||
            (cJSON_IsNumber(probeItem) && probeItem->valueint != 0)) {
            int from = 1, to = 127;
            cJSON* f = cJSON_GetObjectItem(doc, "from");
            cJSON* t = cJSON_GetObjectItem(doc, "to");
            if (f && cJSON_IsNumber(f)) from = f->valueint;
            if (t && cJSON_IsNumber(t)) to   = t->valueint;
            if (from < 1)   from = 1;
            if (to   > 127) to   = 127;
            for (int nid = from; nid <= to; nid++) {
                if (nid == runtimeConfig.canNodeId) continue;   // skip self
                bool already = false;                            // skip routed nodes
                for (uint8_t i = 0; i < nSeen; i++)
                    if (seen[i].nodeId == (uint8_t)nid) { already = true; break; }
                if (already) continue;
                char macStr[40];
                if (!readNodeString((uint8_t)nid, UC2_OD::MAC_ADDRESS, macStr, sizeof(macStr)))
                    continue;   // no response → not present
                cJSON* dev = cJSON_CreateObject();
                cJSON_AddNumberToObject(dev, "canId",         nid);
                cJSON_AddNumberToObject(dev, "deviceType",    -1);
                cJSON_AddNumberToObject(dev, "status",        0);
                cJSON_AddStringToObject(dev, "statusStr",     "idle");
                cJSON_AddStringToObject(dev, "mac",           macStr);
                char tmp[64];
                if (readNodeString((uint8_t)nid, UC2_OD::BUILD_TIMESTAMP, tmp, sizeof(tmp)))
                    cJSON_AddStringToObject(dev, "build", tmp);
                if (readNodeString((uint8_t)nid, UC2_OD::FIRMWARE_VERSION_STRING, tmp, sizeof(tmp)))
                    cJSON_AddStringToObject(dev, "fwVersion", tmp);
                // Name the node after its image: "esp32_UC2_canopen_slave_ledpanel_release.bin"
                // -> "ledpanel", "..._slave_gpio_led_release.bin" -> "gpio_led".
                char kind[32] = "unrouted";
                if (readNodeString((uint8_t)nid, UC2_OD::BOARD_NAME, tmp, sizeof(tmp))) {
                    cJSON_AddStringToObject(dev, "fwImage", tmp);
                    const char* p = strstr(tmp, "_slave_");
                    if (p) {
                        p += 7;
                        const char* e = strstr(p, "_release");
                        if (!e) e = strstr(p, "_debug");
                        if (!e) e = strchr(p, '.');
                        size_t n = e ? (size_t)(e - p) : strlen(p);
                        if (n > 0 && n < sizeof(kind)) { memcpy(kind, p, n); kind[n] = 0; }
                    }
                }
                cJSON_AddStringToObject(dev, "deviceTypeStr", kind);
                cJSON_AddItemToArray(arr, dev);
                nProbed++;
            }
        }

        cJSON_AddItemToObject(resp, "scan", arr);
        cJSON* qidItem = cJSON_GetObjectItem(doc, "qid");
        cJSON_AddNumberToObject(resp, "qid",
            (qidItem && cJSON_IsNumber(qidItem)) ? qidItem->valueint : 0);
        cJSON_AddNumberToObject(resp, "count", nSeen + nProbed);
        return resp;
    }

    // ----- restart: 0 = master self-reboot, else SDO write 1 -> 0x2507 -----
    cJSON* restartItem = cJSON_GetObjectItem(doc, "restart");
    if (restartItem && cJSON_IsNumber(restartItem)) {
        int target = restartItem->valueint;
        if (target == 0) {
            cJSON_AddStringToObject(resp, "status", "rebooting");
            cJSON_AddNumberToObject(resp, "nodeId", 0);
            vTaskDelay(pdMS_TO_TICKS(300));
            esp_restart();
            return resp;  // unreachable
        }
        if (target < 1 || target > 127) {
            cJSON_AddStringToObject(resp, "status", "error");
            cJSON_AddStringToObject(resp, "error", "nodeId out of range");
            return resp;
        }
        bool ok = writeSDO_u8((uint8_t)target,
                              0x2507, 0x00, 1, /*timeoutMs*/ 1000);
        cJSON_AddStringToObject(resp, "status", ok ? "ok" : "error");
        cJSON_AddNumberToObject(resp, "nodeId", target);
        if (!ok) cJSON_AddStringToObject(resp, "error", "SDO write failed");
        return resp;
    }

    // ----- setRemoteNodeId: reassign a remote node's CAN id by SDO (0x250A) ----
    // setRemoteNodeId is always the NEW id. Identify the node EITHER by:
    //   * its current id   — {"setRemoteNodeId":<new>,"target":<cur>,"expectMac":"AA:.."}
    //     (optional expectMac is verified first, so the id only ever binds to
    //      the intended device), OR
    //   * its MAC only     — {"setRemoteNodeId":<new>,"byMac":"AA:BB:CC:DD:EE:FF"}
    //     (the master probes the bus to find which id currently has that MAC —
    //      use this when you don't know / don't care about the current id).
    cJSON* setIdItem  = cJSON_GetObjectItem(doc, "setRemoteNodeId");
    cJSON* targetItem = cJSON_GetObjectItem(doc, "target");
    cJSON* byMacItem  = cJSON_GetObjectItem(doc, "byMac");
    bool   haveTarget = targetItem && cJSON_IsNumber(targetItem);
    bool   haveByMac  = byMacItem  && cJSON_IsString(byMacItem);
    if (setIdItem && cJSON_IsNumber(setIdItem) && (haveTarget || haveByMac)) {
        int newId = setIdItem->valueint;
        if (newId < 1 || newId > 127) {
            cJSON_AddStringToObject(resp, "status", "error");
            cJSON_AddStringToObject(resp, "error", "newId out of range (1..127)");
            return resp;
        }
        int target = -1;
        if (haveByMac) {
            // Probe the bus for the node currently advertising this MAC. Absent
            // ids fast-fail (canReachForSDO), so only present nodes cost time.
            const char* wantMac = byMacItem->valuestring;
            for (int nid = 1; nid <= 127 && target < 0; nid++) {
                if (nid == runtimeConfig.canNodeId) continue;   // skip self
                char macBuf[40];
                if (readNodeString((uint8_t)nid, UC2_OD::MAC_ADDRESS, macBuf, sizeof(macBuf)) &&
                    strcasecmp(macBuf, wantMac) == 0) {
                    target = nid;
                }
            }
            if (target < 0) {
                cJSON_AddStringToObject(resp, "status", "error");
                cJSON_AddStringToObject(resp, "error", "MAC not found on bus");
                cJSON_AddStringToObject(resp, "mac", wantMac);
                return resp;
            }
        } else {
            target = targetItem->valueint;
            if (target < 1 || target > 127) {
                cJSON_AddStringToObject(resp, "status", "error");
                cJSON_AddStringToObject(resp, "error", "target out of range (1..127)");
                return resp;
            }
            cJSON* expectMacItem = cJSON_GetObjectItem(doc, "expectMac");
            if (expectMacItem && cJSON_IsString(expectMacItem)) {
                char macBuf[40];
                if (!readNodeString((uint8_t)target, UC2_OD::MAC_ADDRESS,
                                    macBuf, sizeof(macBuf))) {
                    cJSON_AddStringToObject(resp, "status", "error");
                    cJSON_AddStringToObject(resp, "error", "could not read target MAC");
                    cJSON_AddNumberToObject(resp, "target", target);
                    return resp;
                }
                if (strcasecmp(macBuf, expectMacItem->valuestring) != 0) {
                    cJSON_AddStringToObject(resp, "status", "error");
                    cJSON_AddStringToObject(resp, "error", "MAC mismatch");
                    cJSON_AddStringToObject(resp, "mac", macBuf);
                    cJSON_AddNumberToObject(resp, "target", target);
                    return resp;
                }
            }
        }
        bool ok = writeSDO_u8((uint8_t)target, UC2_OD::COMMANDED_NODE_ID, 0x00,
                              (uint8_t)newId, /*timeoutMs*/ 1000);
        cJSON_AddStringToObject(resp, "status", ok ? "ok" : "error");
        cJSON_AddNumberToObject(resp, "target", target);
        cJSON_AddNumberToObject(resp, "newId",  newId);
        if (haveByMac) cJSON_AddStringToObject(resp, "mac", byMacItem->valuestring);
        if (!ok) cJSON_AddStringToObject(resp, "error", "SDO write failed");
        return resp;
    }

    bool changed = false;
    // Assign CAN OPEN ID: {"task":"/can_act","nodeId":11,"canMotorAxis":1}
    cJSON* nodeIdItem = cJSON_GetObjectItem(doc, "nodeId");
    if (nodeIdItem && cJSON_IsNumber(nodeIdItem) &&
        nodeIdItem->valueint >= 1 && nodeIdItem->valueint <= 127)
    {
        runtimeConfig.canNodeId = (uint8_t)nodeIdItem->valueint;
        changed = true;
    }

    // canMotorAxis: which FocusMotor index the slave dispatches CANopen commands to.
    // The slave's physical stepper is typically at index 1, not 0.
    // Example: {"task":"/can_act","canMotorAxis":1}
    cJSON* axisItem = cJSON_GetObjectItem(doc, "canMotorAxis");
    if (axisItem && cJSON_IsNumber(axisItem) &&
        axisItem->valueint >= 0 && axisItem->valueint <= 3)
    {
        runtimeConfig.canMotorAxis = (uint8_t)axisItem->valueint;
        changed = true;
    }

    if (changed) {
        NVSConfig::saveConfig();
        cJSON_AddStringToObject(resp, "status", "saved");
        cJSON_AddNumberToObject(resp, "nodeId",       runtimeConfig.canNodeId);
        cJSON_AddNumberToObject(resp, "canMotorAxis", runtimeConfig.canMotorAxis);
        cJSON_AddBoolToObject(resp, "resetting", true);
        // Trigger a CANopen communication reset: CO_main_task will re-init the
        // node stack with the new node ID without requiring esp_restart().
        s_requestedReset = CO_RESET_COMM;
    } else {
        cJSON_AddStringToObject(resp, "status", "ok");
        cJSON_AddNumberToObject(resp, "nodeId",       runtimeConfig.canNodeId);
        cJSON_AddNumberToObject(resp, "canMotorAxis", runtimeConfig.canMotorAxis);
    }
    return resp;
}

// ============================================================================
// Pending commands — posted by CO_tmr_task, consumed by loop() (main context).
// Per-axis arrays for motors; separate structs for homing and lasers.
// Writing 'pending = true' last acts as a commit flag (single-byte assignment is
// atomic on Xtensa, so no dedicated mutex is needed for this simple producer-
// consumer pattern).
// ============================================================================
struct PendingAxisCmd {
    volatile bool pending = false;
    int32_t pos   = 0;
    int32_t speed = 0;
    int32_t accel = 0;
    bool    isAbs     = false;
    bool    isStop    = false;
    bool    isForever = false;
};
static PendingAxisCmd s_axisCmds[4];

struct PendingHomingCmd {
    volatile bool pending  = false;
    int32_t speed          = 0;
    int8_t  direction      = 1;
    int32_t timeout        = 5000;
    int32_t endstopRelease = 0;
    uint8_t polarity       = 0;
    bool    hard           = false;  // HOMING_COMMAND == 2
};
static PendingHomingCmd s_homingCmds[4];

struct PendingLaserCmd {
    volatile bool pending = false;
    uint16_t      value   = 0;
};
static PendingLaserCmd s_laserCmds[4];

// Strobed sweep: strobe configuration written by the master into OD
// 0x2107-0x2109, applied from loop() (it touches the LEDC peripheral).
struct PendingStrobeCmd {
    volatile bool pending = false;
    uint8_t       enable  = 0;
    uint32_t      delayUs = 0;
    uint32_t      widthUs = 0;   // matches the OD default, so boot raises no request
};
static PendingStrobeCmd s_strobeCmds[4];

struct PendingHardLimitCmd {
    volatile bool pending  = false;
    bool          isCommand = false;   // true  -> run command (clear)
    bool          isConfig  = false;   // true  -> update enabled/polarity
    uint8_t       enabled  = 0;
    uint8_t       polarity = 0;
};
static PendingHardLimitCmd s_hardlimitCmds[4];

// ============================================================================
// OD <-> Module sync (called from CO_tmr_task)
// Using native UC2 OD entries (0x2000+)
// We poll this every 1ms from the timer task for simplicity and responsiveness; 
// no interrupts or mutexes needed for this one-way communication from OD to Module.
// ============================================================================
void CANopenModule::syncRpdoToModules()
{
    if (runtimeConfig.isSlave()) {
        syncRpdoToModules_slave();
    } else {
        syncRpdoToModules_master();
    }
}

// Slave: which local axis an OD axis (sub-index - 1) drives. Single-axis
// satellites map every OD axis onto their one stepper (REMOTE_MOTOR_AXIS_ID);
// multi-axis satellites (CAN_MULTI_AXIS_SLAVE) map OD axis k to local axis k.
static inline int localAxisFor(int odAx)
{
    return pinConfig.CAN_MULTI_AXIS_SLAVE ? odAx : (int)pinConfig.REMOTE_MOTOR_AXIS_ID;
}

#ifdef TMC_CONTROLLER
// Slave: apply TMC settings written to OD slot `slot` to driver `driver`
// when any of the tracked entries changed.
static void syncTmcSlot(int slot, int driver)
{
    static uint16_t lastMs[4]    = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    static uint16_t lastCur[4]   = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    static uint8_t  lastSg[4]    = {0xFF, 0xFF, 0xFF, 0xFF};
    static uint8_t  lastSemin[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    static uint8_t  lastSemax[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    static uint8_t  lastBlank[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    static uint8_t  lastToff[4]  = {0xFF, 0xFF, 0xFF, 0xFF};
    uint16_t ms    = OD_RAM.x2020_tmc_microsteps[slot];
    uint16_t cur   = OD_RAM.x2021_tmc_rms_current[slot];
    uint8_t  sg    = OD_RAM.x2022_tmc_stallguard_threshold[slot];
    uint8_t  semin = OD_RAM.x2023_tmc_coolstep_semin[slot];
    uint8_t  semax = OD_RAM.x2024_tmc_coolstep_semax[slot];
    uint8_t  blank = OD_RAM.x2025_tmc_blank_time[slot];
    uint8_t  toff  = OD_RAM.x2026_tmc_toff[slot];
    if (ms == lastMs[slot] && cur == lastCur[slot] && sg == lastSg[slot]
        && semin == lastSemin[slot] && semax == lastSemax[slot]
        && blank == lastBlank[slot] && toff == lastToff[slot]) return;
    lastMs[slot] = ms; lastCur[slot] = cur; lastSg[slot] = sg; lastSemin[slot] = semin;
    lastSemax[slot] = semax; lastBlank[slot] = blank; lastToff[slot] = toff;

    TMCData p{};
    // Only forward fields with non-zero values; the OD initial
    // state is all-zero, applying that to the driver would brick
    // the stepper. Zero-valued fields keep the existing values.
    p.msteps      = ms    ? ms    : pinConfig.tmc_microsteps;
    p.rms_current = cur   ? cur   : pinConfig.tmc_rms_current;
    p.sgthrs      = sg    ? sg    : pinConfig.tmc_sgthrs;
    p.semin       = semin ? semin : pinConfig.tmc_semin;
    p.semax       = semax ? semax : pinConfig.tmc_semax;
    p.blank_time  = blank ? blank : pinConfig.tmc_blank_time;
    p.toff        = toff  ? toff  : pinConfig.tmc_toff;
    // Fields not in the OD keep their pinConfig defaults
    p.stall_value = pinConfig.tmc_stall_value;
    p.sedn        = pinConfig.tmc_sedn;
    p.tcoolthrs   = pinConfig.tmc_tcoolthrs;
    // Chopper mode / hold current are not carried over CANopen yet.
    // They MUST be filled in here — p is zero-initialised, and a
    // zero hold_mult_pct would drop the standstill current to 0.
    p.tpwmthrs_sps   = pinConfig.tmc_tpwmthrs_sps;
    p.en_spreadcycle = pinConfig.tmc_en_spreadcycle;
    p.hold_mult_pct  = pinConfig.tmc_hold_multiplier_pct;
    p.hstrt          = pinConfig.tmc_hstrt;
    p.hend           = pinConfig.tmc_hend;

    log_i("TMC OD change slot=%d driver=%d msteps=%u current=%u sgthrs=%u",
          slot, driver, ms, cur, sg);
    TMCController::applyParamsToDriver(p, true, driver);
}
#endif

#ifdef MOTOR_CONTROLLER
// Slave with CAN_MULTI_AXIS_SLAVE: mirror every local axis into its own OD slot
// (SDO reads of 0x2001:k+1 are per axis) and send one status frame per axis on
// COB 0x480+node: on change (>= 10 ms apart) and every 500 ms.
static void publishMultiAxisStatus()
{
    static int32_t  lastPos[4]    = {INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN};
    static uint8_t  lastStatus[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    static uint8_t  lastHoming[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    static uint32_t lastTxMs[4]   = {0, 0, 0, 0};
    const uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    for (int ax = 0; ax < 4 && ax < MOTOR_AXIS_COUNT; ax++) {
        MotorData* md = FocusMotor::getData()[ax];
        if (md == nullptr || md->stpPin < 0) continue;
        FocusMotor::updateData(ax);
        const int32_t pos    = md->currentPosition;
        const uint8_t status = FocusMotor::isRunning(ax) ? 0x01u : 0x00u;
        uint8_t homing = 0;
#ifdef HOME_MOTOR
        HomeData** hd = HomeMotor::getHomeData();
        if (hd && hd[ax]) homing = hd[ax]->homeIsActive ? 1 : hd[ax]->homeResultCode;
#endif
        OD_RAM.x2001_motor_actual_position[ax] = pos;
        OD_RAM.x2004_motor_status_word[ax]     = status;
        OD_RAM.x2016_homing_status[ax]         = homing;

        const bool changed = pos != lastPos[ax] || status != lastStatus[ax] || homing != lastHoming[ax];
        const uint32_t age = now - lastTxMs[ax];
        if (!((changed && age >= 10) || age >= 500)) continue;
        const uint8_t f[8] = { (uint8_t)ax, status, homing, MULTI_AXIS_MARKER,
                               (uint8_t)pos, (uint8_t)(pos >> 8),
                               (uint8_t)(pos >> 16), (uint8_t)(pos >> 24) };
        if (CANopenModule::sendRawFrame(0x480 + runtimeConfig.canNodeId, 8, f)) {
            lastTxMs[ax] = now; lastPos[ax] = pos; lastStatus[ax] = status; lastHoming[ax] = homing;
        }
    }
}
#endif

// Slave: consume RPDO data from OD_RAM and dispatch to local modules
void CANopenModule::syncRpdoToModules_slave()
{
    // Skip motor housekeeping during OTA — avoids competing with the SDO task.
    if (OD_OTA_STATUS == CANOPEN_OTA_RECEIVING ||
        OD_OTA_STATUS == CANOPEN_OTA_VERIFYING) return;

#ifdef MOTOR_CONTROLLER
    uint8_t cmdWord = OD_RAM.x2003_motor_command_word;
    if (cmdWord) {
        for (int ax = 0; ax < 4; ax++) {
            if (cmdWord & (1u << ax)) {
                // Move command for axis ax
                log_i("Received motor command for axis %d: pos=%ld spd=%ld accel=%ld abs=%d forever=%d (cmdWord=0x%02x)",
                    ax, (long)OD_RAM.x2000_motor_target_position[ax],
                    (long)OD_RAM.x2002_motor_speed[ax],
                    (long)OD_RAM.x2006_motor_acceleration[ax],
                    OD_RAM.x2007_motor_is_absolute[ax] != 0,
                    OD_RAM.x200B_motor_is_forever[ax] != 0,
                    cmdWord);
                s_axisCmds[ax].pos   = OD_RAM.x2000_motor_target_position[ax];
                s_axisCmds[ax].speed = (int32_t)OD_RAM.x2002_motor_speed[ax];
                s_axisCmds[ax].accel = (int32_t)OD_RAM.x2006_motor_acceleration[ax];
                s_axisCmds[ax].isAbs     = OD_RAM.x2007_motor_is_absolute[ax] != 0;
                s_axisCmds[ax].isForever = OD_RAM.x200B_motor_is_forever[ax] != 0;
                s_axisCmds[ax].isStop    = false;
                s_axisCmds[ax].pending   = true;  // commit last
            }
            if (cmdWord & (1u << (ax + 4))) {
                log_i("Received STOP command for axis %d (cmdWord=0x%02x)", ax, cmdWord);
                // Stop command for axis ax
                s_axisCmds[ax].isStop  = true;
                s_axisCmds[ax].pending = true;
            }
        }
        OD_RAM.x2003_motor_command_word = 0;
    }

    // Motor enable: detect a change and apply it to the drivers. setEnable()
    // is global (affects all steppers on this board): single-axis satellites
    // watch their own slot, multi-axis satellites every slot.
    {
        static uint8_t s_lastMotorEnable[4] = {0xFF, 0xFF, 0xFF, 0xFF};
        for (int k = 0; k < 4; k++) {
            if (!pinConfig.CAN_MULTI_AXIS_SLAVE && k != (int)pinConfig.REMOTE_MOTOR_AXIS_ID) continue;
            uint8_t en = OD_RAM.x2005_motor_enable[k];
            if (en != s_lastMotorEnable[k]) {
                s_lastMotorEnable[k] = en;
                log_i("Motor enable change ax=%d -> %u", k, en);
                FocusMotor::setEnable(en != 0);
            }
        }
    }

    // Throttle STALE-pending warnings: this is called from CO_tmr_task at 1ms,
    // logging every tick floods the serial port and starves IDLE0 -> task watchdog
    // reset. Only warn once per axis if the pending hasn't been consumed for >200 ms.
    {
        static uint32_t s_pendSince[4] = {0,0,0,0};
        static uint32_t s_lastWarn[4]  = {0,0,0,0};
        uint32_t nowMs = (uint32_t)(esp_timer_get_time() / 1000ULL);
        for (int ax = 0; ax < 4; ax++) {
            if (s_axisCmds[ax].pending) {
                if (s_pendSince[ax] == 0) s_pendSince[ax] = nowMs;
                if (nowMs - s_pendSince[ax] > 200 && nowMs - s_lastWarn[ax] > 1000) {
                    s_lastWarn[ax] = nowMs;
                    ESP_LOGW(TAG_CO, "STALE pending ax=%d pos=%ld spd=%ld stop=%d (cmdWord=0x%02x)",
                             ax, (long)s_axisCmds[ax].pos, (long)s_axisCmds[ax].speed,
                             s_axisCmds[ax].isStop, cmdWord);
                }
            } else {
                s_pendSince[ax] = 0;
                s_lastWarn[ax]  = 0;
            }
        }
    }
#endif

#ifdef AXIS_CONTROLLER
    // Axis closed-loop commands (design v2, WP8). The SDO server has written the
    // host's values into OD_RAM; here we detect changes/doorbells and hand them
    // to AxisController as DEFERRED requests (the actual work — incl. blocking
    // calibration — runs on the main loop task, never here in the CO timer task).
    {
        // Sub-index tolerance: CANopenNode maps SDO sub i -> array slot i-1, and
        // hosts variously address a single-axis slave with sub 1 (slot 0) or
        // sub REMOTE_MOTOR_AXIS_ID+1. Per the OD-axis-remap rule, accept a
        // command in ANY slot and apply it to the ONE physical axis of this
        // node, then re-sync all slots so stale slots never re-trigger.
        int ax = (int)pinConfig.REMOTE_MOTOR_AXIS_ID;
        if (ax >= 0 && ax < 4) {
            uint8_t curMode = AxisController::getFeedback(ax).mode;
            // First pass after boot: seed the OD slots with the controller's
            // actual mode (MONITOR by default when calibrated). Without this,
            // the all-zero boot OD would immediately force OPEN_LOOP.
            static bool s_axisModeSeeded = false;
            if (!s_axisModeSeeded) {
                for (int k = 0; k < 4; k++)
                    OD_RAM.x2042_axis_mode[k] = curMode;
                s_axisModeSeeded = true;
            }
            // MODE (0x2042): apply the first slot that differs from the current
            // mode, then mirror the new mode into every slot.
            for (int s = 0; s < 4; s++) {
                uint8_t desiredMode = OD_RAM.x2042_axis_mode[s];
                if (desiredMode <= 3 && desiredMode != curMode) {
                    AxisController::requestMode(ax, desiredMode);
                    for (int k = 0; k < 4; k++)
                        OD_RAM.x2042_axis_mode[k] = desiredMode;
                    break;
                }
            }
            // RESET doorbell (0x2045): 1=TRUST_ENCODER 2=TRUST_STEPS 3=FORCE_REHOME.
            for (int s = 0; s < 4; s++) {
                uint8_t rst = OD_RAM.x2045_axis_reset[s];
                if (rst != 0) {
                    uint8_t policy = (rst >= 1 && rst <= 3) ? (uint8_t)(rst - 1) : 0;
                    AxisController::requestReset(ax, policy);
                    for (int k = 0; k < 4; k++)
                        OD_RAM.x2045_axis_reset[k] = 0; // clear doorbells
                    break;
                }
            }
            // CALIBRATE doorbell (0x2048): trigger the routine.
            for (int s = 0; s < 4; s++) {
                if (OD_RAM.x2048_axis_calibrate[s] != 0) {
                    AxisController::requestCalibration(ax);
                    for (int k = 0; k < 4; k++)
                        OD_RAM.x2048_axis_calibrate[k] = 0; // clear doorbells
                    break;
                }
            }
        }
    }
#endif

#ifdef HOME_MOTOR
    for (int ax = 0; ax < 4; ax++) {
        if (OD_RAM.x2010_homing_command[ax]) {
            s_homingCmds[ax].speed          = (int32_t)OD_RAM.x2011_homing_speed[ax];
            s_homingCmds[ax].direction      = OD_RAM.x2012_homing_direction[ax];
            s_homingCmds[ax].timeout        = (int32_t)OD_RAM.x2013_homing_timeout[ax];
            s_homingCmds[ax].endstopRelease = OD_RAM.x2014_homing_endstop_release[ax];
            s_homingCmds[ax].polarity       = OD_RAM.x2015_homing_endstop_polarity[ax];
            s_homingCmds[ax].hard           = OD_RAM.x2010_homing_command[ax] == 2;
            s_homingCmds[ax].pending        = true;
            OD_RAM.x2010_homing_command[ax] = 0;
        }
    }
#endif

#ifdef MOTOR_CONTROLLER
    // TODO: Is this actually working? 
    // Hard-limit config and clear-command
    for (int ax = 0; ax < 4; ax++) {
        // command word: 1 = clear triggered flag + lockout
        if (OD_RAM.x2030_hardlimit_command[ax]) {
            s_hardlimitCmds[ax].isCommand = true;
            s_hardlimitCmds[ax].isConfig  = false;
            s_hardlimitCmds[ax].pending   = true;
            OD_RAM.x2030_hardlimit_command[ax] = 0;
        }
        // enabled/polarity — arm on any write (master sets these before command)
        static uint8_t lastEn[4]  = {0xFF, 0xFF, 0xFF, 0xFF};
        static uint8_t lastPol[4] = {0xFF, 0xFF, 0xFF, 0xFF};
        static bool    hlInitialized[4] = {false, false, false, false};
        // On first sync, prime lastEn/lastPol from OD_RAM without dispatching a
        // CONFIG. This prevents the slave from overwriting the hardlimit values
        // loaded by FocusMotor::fill_data() (preferences fallback to pinConfig
        // defaults — e.g. enabled-by-default on canopen_slave_motor) with the
        // OD's zero-initialised contents on every reboot.
        if (!hlInitialized[ax]) {
            lastEn[ax]  = OD_RAM.x2031_hardlimit_enabled[ax];
            lastPol[ax] = OD_RAM.x2032_hardlimit_polarity[ax];
            hlInitialized[ax] = true;
            // Also push the locally-loaded values into the OD so masters that
            // SDO-read them get the actual active configuration. We only do
            // this for the local axis owned by this slave.
            if (localAxisFor(ax) == ax) {
                MotorData* md = FocusMotor::getData()[ax];
                if (md) {
                    OD_RAM.x2031_hardlimit_enabled[ax]  = md->hardLimitEnabled  ? 1 : 0;
                    OD_RAM.x2032_hardlimit_polarity[ax] = md->hardLimitPolarity ? 1 : 0;
                    lastEn[ax]  = OD_RAM.x2031_hardlimit_enabled[ax];
                    lastPol[ax] = OD_RAM.x2032_hardlimit_polarity[ax];
                }
            }
        }
        if (OD_RAM.x2031_hardlimit_enabled[ax]  != lastEn[ax]  ||
            OD_RAM.x2032_hardlimit_polarity[ax] != lastPol[ax]) {
            lastEn[ax]  = OD_RAM.x2031_hardlimit_enabled[ax];
            lastPol[ax] = OD_RAM.x2032_hardlimit_polarity[ax];
            s_hardlimitCmds[ax].enabled  = lastEn[ax];
            s_hardlimitCmds[ax].polarity = lastPol[ax];
            s_hardlimitCmds[ax].isConfig  = true;
            s_hardlimitCmds[ax].isCommand = false;
            s_hardlimitCmds[ax].pending   = true;
        }
    }
#endif

#ifdef LASER_CONTROLLER
    // Strobed sweep: strobe configuration from the master (applied in loop()).
    for (int ch = 0; ch < 4; ch++) {
        const uint8_t  en = OD_RAM.x2107_laser_strobe_enable[ch];
        const uint32_t d  = OD_RAM.x2108_laser_strobe_delay_us[ch];
        const uint32_t w  = OD_RAM.x2109_laser_strobe_width_us[ch];
        if (s_strobeCmds[ch].enable != en || s_strobeCmds[ch].delayUs != d ||
            s_strobeCmds[ch].widthUs != w) {
            s_strobeCmds[ch].enable  = en;
            s_strobeCmds[ch].delayUs = d;
            s_strobeCmds[ch].widthUs = w;
            s_strobeCmds[ch].pending = true;
        }
    }

    for (int ch = 0; ch < 4; ch++) {
        uint16_t v = OD_RAM.x2100_laser_pwm_value[ch];
        // Only arm pending when the OD value actually changed from the last dispatched value.
        // Using OR (!pending || value!=v) caused an infinite loop: loop() clears pending,
        // syncRpdoToModules() immediately re-arms it with the same value, ad infinitum.
        if (s_laserCmds[ch].value != v) {
            s_laserCmds[ch].value   = v;
            s_laserCmds[ch].pending = true;
        }
    }
#endif

#ifdef LED_CONTROLLER
    // LED mode: detect changes to mode/brightness/colour and dispatch
        if (0)
            log_i("LED mode check: mode=%u bright=%u colour=0x%06X",
                (unsigned)OD_RAM.x2200_led_array_mode,
                (unsigned)OD_RAM.x2201_led_brightness,
                (unsigned)OD_RAM.x2202_led_uniform_colour);
        static uint8_t  lastLedMode   = 0xFF;
        static uint8_t  lastLedBright = 0xFF;
        static uint32_t lastLedColour = 0xFFFFFFFF;
        uint8_t  curMode   = OD_RAM.x2200_led_array_mode;
        uint8_t  curBright = OD_RAM.x2201_led_brightness;
        uint32_t curColour = OD_RAM.x2202_led_uniform_colour;
        if (curMode != lastLedMode || curBright != lastLedBright || curColour != lastLedColour) {
            lastLedMode   = curMode;
            lastLedBright = curBright;
            lastLedColour = curColour;
            LedController::setMode(curMode, curBright, curColour);
        }
    
    // LED pattern: detect changes to pattern id/speed
        static uint8_t  lastPatternId    = 0xFF;
        static uint16_t lastPatternSpeed = 0xFFFF;
        uint8_t  curPat   = OD_RAM.x2220_led_pattern_id;
        uint16_t curSpeed = OD_RAM.x2221_led_pattern_speed;
        if (curPat != lastPatternId || curSpeed != lastPatternSpeed) {
            lastPatternId    = curPat;
            lastPatternSpeed = curSpeed;
            LedController::setPattern(curPat, curSpeed);
        }
    
#endif

#ifdef GALVO_CONTROLLER
    // Galvo command word is a doorbell: the master writes a nonzero code via
    // SDO, we execute it and clear the word back to GALVO_CMD_IDLE (0). We must
    // NOT treat 0 as a command — doing so, combined with the self-clear below,
    // made the cleared state look like a fresh "stop" on the very next sync
    // cycle and killed every scan right after it started. So: skip 0, and use
    // the dedicated GALVO_CMD_STOP code for stops.
    {
        uint8_t cmd = OD_RAM.x2602_galvo_command_word;
        if (cmd != GALVO_CMD_IDLE) {
            switch (cmd) {
                case GALVO_CMD_GOTO: // Goto XY / park — stops any scan, drives DAC directly
                    log_i("Galvo goto command: x=%u y=%u",
                          (unsigned)OD_RAM.x2600_galvo_target_position[0],
                          (unsigned)OD_RAM.x2600_galvo_target_position[1]);
                    GalvoController::gotoXY((uint16_t)OD_RAM.x2600_galvo_target_position[0],
                                            (uint16_t)OD_RAM.x2600_galvo_target_position[1]);
                    break;
                case GALVO_CMD_LINE: // Line scan (single line: ny forced to 1 below)
                    log_i("Galvo line scan command received");
                    // fall through — same raster path, ny is clamped to 1
                case GALVO_CMD_RASTER: { // Raster scan
                    log_i("Galvo raster scan command received: x_start=%u y_start=%u x_steps=%u y_steps=%u x_step=%d y_step=%d speed=%u pre_us=%u post_us=%u trigger=%u",
                          (unsigned)OD_RAM.x260B_galvo_x_start,
                          (unsigned)OD_RAM.x260C_galvo_y_start,
                          (unsigned)OD_RAM.x2605_galvo_n_steps_line,
                          (unsigned)OD_RAM.x2606_galvo_n_steps_pixel,
                          (int32_t)OD_RAM.x260D_galvo_x_step,
                          (int32_t)OD_RAM.x260E_galvo_y_step,
                          (unsigned)OD_RAM.x2604_galvo_scan_speed,
                          (unsigned)OD_RAM.x2609_galvo_t_pre_us,
                          (unsigned)OD_RAM.x260A_galvo_t_post_us,
                          (unsigned)OD_RAM.x260F_galvo_camera_trigger_mode);
                    ScanConfig cfg;
                    cfg.x_min = (uint16_t)OD_RAM.x260B_galvo_x_start;
                    cfg.y_min = (uint16_t)OD_RAM.x260C_galvo_y_start;
                    cfg.nx = OD_RAM.x2605_galvo_n_steps_line;
                    cfg.ny = (cmd == GALVO_CMD_LINE) ? 1 : OD_RAM.x2606_galvo_n_steps_pixel;
                    int32_t xStep = OD_RAM.x260D_galvo_x_step;
                    int32_t yStep = OD_RAM.x260E_galvo_y_step;
                    // step == 0: the far edge of the window was sent exactly in
                    // GALVO_TARGET_POSITION sub 1 (X) / sub 2 (Y). An integer
                    // step shrank the window (256 px over 3000 counts -> 2816,
                    // 1024 px -> 2048). A non-zero step is the legacy encoding.
                    cfg.x_max = xStep ? (uint16_t)(cfg.x_min + cfg.nx * xStep)
                                      : (uint16_t)OD_RAM.x2600_galvo_target_position[0];
                    cfg.y_max = yStep ? (uint16_t)(cfg.y_min + cfg.ny * yStep)
                                      : (uint16_t)OD_RAM.x2600_galvo_target_position[1];
                    cfg.sample_period_us = (uint16_t)OD_RAM.x2604_galvo_scan_speed;
                    cfg.pre_samples = OD_RAM.x2609_galvo_t_pre_us;
                    cfg.fly_samples = OD_RAM.x260A_galvo_t_post_us;
                    cfg.frame_count = 0; // Infinite until stopped
                    cfg.enable_trigger = galvoTriggerMode(OD_RAM.x260F_galvo_camera_trigger_mode);
                    cfg.hw_pixel_clock = galvoHwClock(OD_RAM.x260F_galvo_camera_trigger_mode);
                    // bidirectional + line_settle_samples ride in the reused
                    // d_steps slots (see DeviceRouter::handleGalvoAct). Line scan
                    // (single line) is always unidirectional.
                    cfg.bidirectional = (cmd == GALVO_CMD_LINE) ? 0
                                        : (uint8_t)(OD_RAM.x2607_galvo_d_steps_line ? 1 : 0);
                    cfg.line_settle_samples = OD_RAM.x2608_galvo_d_steps_pixel;
                    log_i("Galvo raster extras: bidirectional=%u line_settle=%u hw_clock=%u",
                          (unsigned)cfg.bidirectional, (unsigned)cfg.line_settle_samples,
                          (unsigned)cfg.hw_pixel_clock);
                    if (!GalvoController::setConfig(cfg)) {
                        // Rejected (line > SCANNER_MAX_LINE_SAMPLES, bad range, ...):
                        // do NOT start(), that would re-arm the previous scan.
                        log_e("Galvo raster config rejected, not starting");
                        break;
                    }
                    // Reset to raster mode — a prior arbitrary-point scan (0x2610)
                    // would otherwise leave the scanner in ARBITRARY mode.
                    GalvoController::setScanMode(SCAN_MODE_RASTER);
                    GalvoController::start();
                    break;
                }
                case GALVO_CMD_CIRCLE: { // Circle (ring) scan, parameters in 0x2611
                    const CircleConfig circle =
                        GalvoController::circleFromCan(OD_RAM.x2611_galvo_circle);
                    const char* why = nullptr;
                    log_i("Galvo circle command: centre (%u, %u) r (%u, %u) %u points %lu us/turn",
                          circle.cx, circle.cy, circle.rx, circle.ry, circle.points,
                          (unsigned long)circle.period_us);
                    if (!GalvoController::setCircle(circle, GalvoCircleSub::CAN_BITS, &why)) {
                        // Do NOT start(): that would re-arm the previous pattern
                        log_e("Galvo circle rejected, not starting: %s", why ? why : "?");
                        break;
                    }
                    GalvoController::setScanMode(SCAN_MODE_CIRCLE);
                    GalvoController::start();
                    break;
                }
                case GALVO_CMD_STOP: // Stop
                    log_i("Galvo stop command received");
                    GalvoController::stop();
                    break;
                case GALVO_CMD_ESTOP: // Emergency stop
                    log_i("Galvo emergency stop command received");
                    GalvoController::stop();
                    break;
                default:
                    log_w("Galvo unknown command word: %u", (unsigned)cmd);
                    break;
            }
            OD_RAM.x2602_galvo_command_word = GALVO_CMD_IDLE;
        }
    }
#endif

#ifdef TMC_CONTROLLER
    // TMC params: apply on change. Single-axis satellites read their own slot
    // and drive their only driver; multi-axis satellites map slot k to driver k.
    if (pinConfig.CAN_MULTI_AXIS_SLAVE) {
        for (int k = 0; k < 4; k++) syncTmcSlot(k, k);
    } else if (pinConfig.REMOTE_MOTOR_AXIS_ID < 4) {
        syncTmcSlot(pinConfig.REMOTE_MOTOR_AXIS_ID, 0);
    }
#endif

#ifdef CAN_CONTROLLER_CANOPEN
    // Reboot command: master writes 1 to 0x2507; slave performs ESP.restart().
    {
        uint8_t v = OD_RAM.x2507_reboot_command;
        if (v != 0) {
            log_i("Reboot command received via CANopen — restarting in 200 ms");
            OD_RAM.x2507_reboot_command = 0;
            // Defer slightly so the SDO server can complete its response frame
            vTaskDelay(pdMS_TO_TICKS(200));
            ESP.restart();
        }
    }

    // Commanded node-id (0x250A): master writes 1..127 to reassign this node's
    // CAN id (provisioning, e.g. keyed by MAC). Persist to NVS and trigger a
    // CANopen comm reset so the new id takes effect without a full reboot — same
    // mechanism as the local /can_act nodeId change. The reset is deferred ~250 ms
    // so the SDO write's response frame is sent on the *current* id before the
    // stack re-inits on the new one (otherwise the master's writeSDO times out
    // even when the assignment succeeded). vTaskDelay is avoided here so the 1 ms
    // CO_tmr_task loop keeps servicing PDOs/SDO in the meantime.
    {
        static uint32_t pendingResetAtMs = 0;
        uint8_t newId = OD_RAM.x250A_commanded_node_id;
        if (pendingResetAtMs == 0 && newId != 0) {
            if (newId <= 127 && newId != runtimeConfig.canNodeId) {
                log_i("Commanded node-id %u via CANopen (was %u) — save + deferred reset",
                      newId, runtimeConfig.canNodeId);
                runtimeConfig.canNodeId = newId;
                NVSConfig::saveConfig();
                pendingResetAtMs = millis() + 250;
            }
            OD_RAM.x250A_commanded_node_id = 0;  // consume (also clears no-op/out-of-range)
        }
        if (pendingResetAtMs != 0 && (int32_t)(millis() - pendingResetAtMs) >= 0) {
            pendingResetAtMs = 0;
            s_requestedReset = CO_RESET_COMM;
        }
    }
#endif

#ifdef MOTOR_CONTROLLER
    // Strobed sweep: position latch on/off from the master (OD 0x200E).
    {
        bool want = false;
        for (int ax = 0; ax < 4; ax++) want = want || OD_RAM.x200E_motor_sync_latch_enable[ax] != 0;
        if (want != SyncLatch::enabled()) SyncLatch::setEnabled(want);
    }
#endif
}

// Master: drain RPDO-written OD_RAM entries into the remote slave cache.
// Called every 1 ms from CO_tmr_task. Detects running->stopped transitions
// and emits async serial notifications.
RemoteSlaveState CANopenModule::s_remoteSlaves[REMOTE_SLAVE_SLOTS] = {};

#ifdef MOTOR_CONTROLLER
// Apply one motor feedback update (position / running / homing) to the REMOTE
// motor routes it belongs to: routes on nodeId, and - for multi-axis satellites -
// with subAxis == matchSub. matchSub < 0: single-axis satellite, one physical
// axis per node, every route on that node matches.
static void applyRemoteMotorUpdate(RemoteSlaveState& slave, int32_t newPos, uint8_t newStatus,
                                   uint8_t newHoming, uint8_t nodeId, int matchSub)
{
    // Skip if nothing changed AND we've already initialised
    if (slave.seen
        && newPos    == slave.motorPosition
        && newStatus == slave.motorStatus
        && newHoming == slave.homingStatus) return;

    bool wasRunning = slave.seen && (slave.motorStatus & 0x01) != 0;
    bool nowRunning = (newStatus & 0x01) != 0;
    bool firstSeen  = !slave.seen;
    uint8_t prevHoming = slave.seen ? slave.homingStatus : 0;

    slave.motorPosition = newPos;
    slave.motorStatus   = newStatus;
    slave.homingStatus  = newHoming;
    slave.lastUpdateMs  = millis();
    slave.seen          = true;

    for (uint8_t logicalAx = 0; logicalAx < MOTOR_AXIS_COUNT; logicalAx++) {
        const auto* route = UC2::RoutingTable::find(UC2::RouteEntry::MOTOR, logicalAx);
        if (!route || route->where != UC2::RouteEntry::REMOTE) continue;
        if (route->nodeId != nodeId) continue;
        if (matchSub >= 0 && route->subAxis != matchSub) continue;

        // Mirror into FocusMotor data so /motor_get keeps working
        MotorData* md = FocusMotor::getData()[logicalAx];
        if (md) {
            md->currentPosition = newPos;
            md->stopped         = !nowRunning;
        }

        // Detect running -> stopped transition -> emit position JSON
        // (matches FocusMotor::sendMotorPos format) and report completion via QidRegistry.
        // ImSwitch / PS4 controller path watch for {"steppers":[{...,"isDone":1}]}.
        if (wasRunning && !nowRunning) {
            log_i("Node %u axis %d (motor %d) DONE pos=%ld", nodeId, matchSub, logicalAx, (long)newPos);

            cJSON* root = cJSON_CreateObject();
            if (root) {
                cJSON* stprs = cJSON_AddArrayToObject(root, "steppers");
                cJSON* item  = cJSON_CreateObject();
                if (stprs && item) {
                    cJSON_AddNumberToObject(item, "stepperid", logicalAx);
                    cJSON_AddNumberToObject(item, "position",  newPos);
                    cJSON_AddNumberToObject(item, "isDone",    1);
                    if (newStatus & MOTOR_STATUS_LIMIT_STOP)
                        cJSON_AddNumberToObject(item, "hardLimit", 1);
                    cJSON_AddItemToArray(stprs, item);
                    cJSON_AddNumberToObject(root, "qid", md ? md->qid : -1);
                    char* jsonStr = cJSON_PrintUnformatted(root);
                    if (jsonStr) {
                        SerialProcess::safeSendJsonString(jsonStr);
                        free(jsonStr);
                    }
                } else if (item) {
                    cJSON_Delete(item);
                }
                cJSON_Delete(root);
            }

            if (md && md->qid > 0) {
                QidRegistry::reportActionDone(md->qid);
            }
        }

#ifdef HOME_MOTOR
        // Remote homing-done push: the slave reports its homing phase via OD
        // 0x2016 (0=idle,1=homing,2=done,3=timeout). When a finished result
        // (>=2) arrives for an axis this master dispatched a home to, emit the
        // SAME {"home":{...},"qid":N} event the LOCAL path produces, reusing
        // HomeMotor::sendHomeDone() (reads the mirrored currentPosition and the
        // qid cached at dispatch), and stop the master-side timeout watchdog.
        // Gating on homeIsActive avoids spurious events from a slave that homed
        // on its own and guarantees a single report per run.
        HomeData** hd = HomeMotor::getHomeData();
        // Mirror the result for HomeMotor::isHomed(). The satellite holds it in
        // RAM only, so it drops to 0 here when that node restarts.
        if (hd && hd[logicalAx]) hd[logicalAx]->homeResultCode = newHoming >= 2 ? newHoming : 0;
        if (md && newHoming >= 2 && newHoming != prevHoming) {
            if (hd && hd[logicalAx] && hd[logicalAx]->homeIsActive) {
                const char* hstatus = (newHoming == 3) ? "timeout" : "done";
                log_i("Remote home %s: node %u (motor %d) pos=%ld",
                      hstatus, nodeId, logicalAx, (long)newPos);
                HomeMotor::sendHomeDone(logicalAx, hstatus);  // reads md->currentPosition + hd->qid
                hd[logicalAx]->homeIsActive = false;
                md->isHoming = false;
            }
        }
#endif

        if (firstSeen) {
            log_i("Node %u (motor %d) FIRST SEEN pos=%ld running=%d",
                  nodeId, logicalAx, (long)newPos, (int)nowRunning);
        }
    }
}
#endif

void CANopenModule::syncRpdoToModules_master()
{
#ifdef MOTOR_CONTROLLER
    // Single-axis satellites: RPDO slot k = TPDO1 of node RPDO_FIRST_NODE + k
    for (uint8_t slot = 0; slot < REMOTE_SLAVE_SLOTS; slot++) {
        const uint8_t node = RPDO_FIRST_NODE + slot;
        if (multiAxisIndex(node) >= 0) continue;   // that node reports per axis
        applyRemoteMotorUpdate(s_remoteSlaves[slot],
                               OD_RAM.x2001_motor_actual_position[slot],
                               OD_RAM.x2004_motor_status_word[slot],
                               OD_RAM.x2016_homing_status[slot], node, -1);
    }
    // Multi-axis satellites: one status frame per axis on 0x480+node
    for (int i = 0; i < MULTI_AXIS_NODES; i++) {
        const uint8_t node = s_maNode[i];
        if (node == 0) continue;
        for (uint8_t ax = 0; ax < 4; ax++) {
            portENTER_CRITICAL(&s_maMux);
            const MultiAxisRaw r = s_maRaw[i][ax];
            portEXIT_CRITICAL(&s_maMux);
            if (!r.valid) continue;
            applyRemoteMotorUpdate(s_maState[i][ax], r.pos, r.status, r.homing, node, ax);
        }
    }
#endif
}

void CANopenModule::syncModulesToTpdo()
{
    // Skip TPDO updates during OTA — avoids competing with the SDO task.
    if (OD_OTA_STATUS == CANOPEN_OTA_RECEIVING ||
        OD_OTA_STATUS == CANOPEN_OTA_VERIFYING) return;

    /*
    This function pushes the current module state into the TPDOs.
    It is called every 1 ms from the CO_tmr_task, but only updates 
    the TPDO data when there are changes to report (e.g. motor position/status changes).

    */
    // Always update system stats (useful for all roles)
    OD_RAM.x2503_uptime_seconds = (uint32_t)(xTaskGetTickCount() / configTICK_RATE_HZ);
    OD_RAM.x2504_free_heap_bytes = (uint32_t)esp_get_free_heap_size();

    // Only slaves need to push module state into OD for TPDOs
    if (!runtimeConfig.isSlave()) return;

#ifdef LEDPANEL_CONTROLLER
    OD_RAM.x2A01_display_state = LedPanel::stateWord();   // read by the master's /display_get
#endif

#ifdef MOTOR_CONTROLLER
    if (pinConfig.CAN_MULTI_AXIS_SLAVE) {
        publishMultiAxisStatus();
    } else {
    int localAxis = (int)pinConfig.REMOTE_MOTOR_AXIS_ID;
    FocusMotor::updateData(localAxis);
    MotorData* md = FocusMotor::getData()[localAxis];
    if (md == nullptr) return;

    bool isRunning = FocusMotor::isRunning(localAxis);
    int32_t newPos = md->currentPosition;
    uint8_t newStatus = isRunning ? 0x01u : 0x00u;
    if (FocusMotor::stoppedByLimit(localAxis)) newStatus |= MOTOR_STATUS_LIMIT_STOP;

    // Heartbeat toggle: flip bit 1 of statusWord every 1 s so that the
    // master's RPDO consumer always sees a data change and refreshes
    // lastUpdateMs, even when the motor is idle. Bit 0 = running (semantic),
    // bit 1 = heartbeat toggle (ignored by master when evaluating running).
    static uint8_t  s_heartbeatToggle = 0;
    static uint32_t s_lastKeepaliveMs = 0;
    uint32_t nowMs = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    if ((nowMs - s_lastKeepaliveMs) >= 1000) {
        s_heartbeatToggle ^= 0x02;  // toggle bit 1
        s_lastKeepaliveMs  = nowMs;
    }
    newStatus |= s_heartbeatToggle;

    // Homing phase, pushed alongside motor state so the master can fire an async
    // home-done event (see syncRpdoToModules_master). 0=idle,1=homing,2=done,3=timeout.
    // Latched in HomeMotor::sendHomeDone()/cleared in startHome(), so a finished
    // result stays readable until the next run even though homeIsActive flips off.
    uint8_t newHoming = 0;
#ifdef HOME_MOTOR
    {
        HomeData** hd = HomeMotor::getHomeData();
        if (hd && hd[localAxis])
            newHoming = hd[localAxis]->homeIsActive ? 1 : hd[localAxis]->homeResultCode;
    }
#endif

    static int32_t s_lastPos    = INT32_MIN;
    static uint8_t s_lastStatus = 0xFF;
    static uint8_t s_lastHoming = 0xFF;

    if (newPos != s_lastPos || newStatus != s_lastStatus || newHoming != s_lastHoming) {
        for (int ax = 0; ax < 4; ax++) {
            OD_RAM.x2001_motor_actual_position[ax] = newPos;
            OD_RAM.x2004_motor_status_word[ax]     = newStatus;
            OD_RAM.x2016_homing_status[ax]         = newHoming;
        }
        s_lastPos    = newPos;
        s_lastStatus = newStatus;
        s_lastHoming = newHoming;

        // Request TPDO1 transmission on next CO_process_TPDO cycle
        if (CO != NULL && CO->TPDO != NULL) {
            CO_TPDOsendRequest(&CO->TPDO[0]);
        }

        static uint32_t s_lastSyncLogMs = 0;
        if (nowMs - s_lastSyncLogMs >= 1000) {
            s_lastSyncLogMs = nowMs;
            /*
            (TAG_CO, "syncModulesToTpdo: local-ax%d pos=%ld running=%d -> TPDO1",
                     localAxis, (long)newPos, (int)isRunning);
                     */
        }
    }

#ifdef AXIS_CONTROLLER
    // Push AxisController feedback into the SDO-readable AXIS block (0x2040+) so
    // the master can poll it. Read-back only (measured/error/health/fault/etc.);
    // x2042 mode is a command input and is NOT written back here to avoid
    // clobbering a pending host mode change. All values in STEPS except raw.
    if (localAxis >= 0 && localAxis < 4) {
        AxisFeedback afb = AxisController::getFeedback(localAxis);
        AxisCalibration acal = AxisController::getCalibration(localAxis);
        OD_RAM.x2040_axis_measured_steps[localAxis]       = afb.measuredSteps;
        OD_RAM.x2041_axis_position_error_steps[localAxis] = afb.positionErrorSteps;
        OD_RAM.x2043_axis_health[localAxis]               = afb.health;
        OD_RAM.x2044_axis_fault[localAxis]                = afb.fault;
        OD_RAM.x2046_axis_calibrated[localAxis]           = afb.calibrated ? 1 : 0;
        OD_RAM.x2047_axis_referenced[localAxis]           = afb.referenced ? 1 : 0;
        OD_RAM.x2049_axis_counts_per_step_q16[localAxis]  = acal.countsPerStep_q16 * acal.countSign;
        OD_RAM.x204A_axis_backlash_steps[localAxis]       = axisCountsToSteps(acal, acal.backlashCounts);
        OD_RAM.x204B_axis_raw_counts[localAxis]           = (int32_t)afb.rawCounts;
    }
#endif
    } // single-axis satellite
#endif

#ifdef GALVO_CONTROLLER
    // Galvo state: push status word into OD for TPDO
    {
        uint8_t galvoStatus = 0;
        if (GalvoController::isRunning()) galvoStatus |= 0x01;  // bit 0: moving
        if (GalvoController::isRunning()) galvoStatus |= 0x02;  // bit 1: scan active

        static uint8_t s_lastGalvoStatus = 0xFF;
        if (galvoStatus != s_lastGalvoStatus) {
            OD_RAM.x2603_galvo_status_word = galvoStatus;
            s_lastGalvoStatus = galvoStatus;
        }
    }
#endif
}

// ============================================================================
// Public API
// ============================================================================
void CANopenModule::setup()
{
    log_i("Starting CANopen stack (node-id=%d, TX=%d, RX=%d)...",
             runtimeConfig.canNodeId, pinConfig.CAN_TX, pinConfig.CAN_RX);

    // The CANopenNode library logs every CAN frame at INFO level under these tags.
    // Reduce to WARN to prevent serial interleaving with FocusMotor/Arduino logs.
    esp_log_level_set("CO_INT",         ESP_LOG_WARN);
    esp_log_level_set("CO_INT_PROCESS", ESP_LOG_WARN);

    CAN_ctrl_task_sem = xSemaphoreCreateBinary();
    s_sdoMutex = xSemaphoreCreateMutex();
    CAN_TX_queue = xQueueCreate(32, sizeof(CANMessages));
    CAN_RX_queue = xQueueCreate(32, sizeof(CANMessages));

    // Start TWAI controller task
    xSemaphoreGive(CAN_ctrl_task_sem);
    xTaskCreatePinnedToCore(CAN_ctrl_task, "TWAI_ctrl", 4096, NULL,
                            CAN_CTRL_TASK_PRIO, NULL, tskNO_AFFINITY);
    vTaskDelay(pdMS_TO_TICKS(100));

    // Start CANopen main task
    xTaskCreatePinnedToCore(CO_main_task, "CO_MAIN", 6000, NULL,
                            CANOPEN_TASK_PRIO, NULL, tskNO_AFFINITY);
    vTaskDelay(pdMS_TO_TICKS(100));

    // Node liveness is heartbeat-driven: every node produces a heartbeat at
    // x1017_producerHeartbeatTime (1000 ms) and the RX hook in CAN_ctrl_task
    // stamps s_nodeLastSeenMs from those 0x700 frames, so isNodeReachable()
    // becomes true ~1 s after a slave boots — no active SDO polling needed.
}

void CANopenModule::loop()
{
#ifndef CANOPEN_OTA_NO_RECEIVER
    CanOpenOTA::checkProbation(s_lastTxOkMs);
#endif
    // NMT state monitoring
    if (CO != NULL && CO->NMT != NULL) {
        static uint8_t prevState = 0xFF;
        uint8_t curState = CO->NMT->operatingState;
        if (curState != prevState) {
            prevState = curState;
            const char* stateStr = "unknown";
            switch (curState) {
                case CO_NMT_INITIALIZING:    stateStr = "INITIALIZING"; break;
                case CO_NMT_PRE_OPERATIONAL: stateStr = "PRE-OPERATIONAL"; break;
                case CO_NMT_OPERATIONAL:     stateStr = "OPERATIONAL"; break;
                case CO_NMT_STOPPED:         stateStr = "STOPPED"; break;
            }
            log_i("NMT state changed -> %s (%d)", stateStr, curState);
        }
    }

    // Master: slave state is pushed via TPDO -> RPDO (see syncRpdoToModules_master).
    // No SDO polling needed. /motor_get reads from s_remoteSlaves cache.

#ifdef MOTOR_CONTROLLER
    // Dispatch pending motor move/stop commands (per OD axis).
    // runtimeConfig.canMotorAxis remaps the OD axis index (as written by the master) to
    // the local FocusMotor axis that has the physical stepper wired up.
    // Example: master always writes OD-axis 0; slave motor is at FocusMotor index 1 →
    //          canMotorAxis = 1.
    for (int ax = 0; ax < 4; ax++) {
        if (!s_axisCmds[ax].pending) continue;
        s_axisCmds[ax].pending = false;
        // Single-axis satellite: pinConfig.REMOTE_MOTOR_AXIS_ID is the physical
        // stepper. Multi-axis satellite: OD axis k drives local axis k.
        int localAxis = localAxisFor(ax);
        if (FocusMotor::getData()[localAxis] == nullptr) {
            ESP_LOGW(TAG_CO, "Motor dispatch: OD-ax%d -> local-ax%d is null; check REMOTE_MOTOR_AXIS_ID", ax, localAxis);
            continue;
        }
        MotorData* m = FocusMotor::getData()[localAxis];
#ifdef HOME_MOTOR
        // TODO: Think about this:  Don't let CAN-delivered motor commands (e.g. PS4 joystick PSx packets
        // streamed continuously from the master) preempt an active homing run.
        // Drop them silently so the homing state machine retains exclusive
        // control of the axis.
        HomeData** hdAll = HomeMotor::getHomeData();
        if (hdAll && hdAll[localAxis] && hdAll[localAxis]->homeIsActive) {
            // NOTE: we intentionally do NOT drop motor commands during homing.
            // The host must ALWAYS be able to stop the motor (a CAN STOP has to
            // get through), so blocking motor_act here is not acceptable. Moves
            // that arrive mid-home are allowed through as well.
            log_d("Motor cmd for axis %d arrived during homing - passing through (STOP must always work)", localAxis);
        }
#endif
        if (s_axisCmds[ax].isStop) {
            m->isStop    = true;
            m->isforever = false;
            log_i("Dispatch motor STOP OD-ax%d -> local-ax%d", ax, localAxis);
            // Use stopStepper(); calling startStepper() with target=0,isforever=false
            // makes FAS attempt move(0) which never starts -> "motor never got going".
            FocusMotor::stopStepper(localAxis);
        } else {
            m->targetPosition   = s_axisCmds[ax].pos;
            m->speed            = s_axisCmds[ax].speed;
            m->absolutePosition = s_axisCmds[ax].isAbs;
            m->isforever        = s_axisCmds[ax].isForever;
            m->isStop           = false;
            m->stopped          = false;
            // Use received acceleration; keep existing value if non-zero; fall back to 40000
            if (s_axisCmds[ax].accel > 0)
                m->acceleration = s_axisCmds[ax].accel;
            else if (m->acceleration <= 0)
                m->acceleration = 40000;
            /*
            log_i("Dispatch motor OD-ax%d -> local-ax%d: pos=%ld spd=%ld accel=%ld abs=%d",
                     ax, localAxis, (long)m->targetPosition, (long)m->speed,
                     (long)m->acceleration, m->absolutePosition);
            */
#ifdef AXIS_CONTROLLER
            // Closed-loop dispatch (design v2): when the axis is in a feedback
            // mode, hand the bounded move to AxisController (MONITOR divergence
            // check / CORRECT verify+retry / SERVO PID). Forever/jog moves stay
            // on the plain open-loop path.
            if (!m->isforever &&
                AxisController::getFeedback(localAxis).mode != MODE_OPEN_LOOP) {
                AxisController::moveToWithMode(localAxis, m->targetPosition, m->speed,
                                               m->absolutePosition, 0xFF /*axis mode*/);
                continue;
            }
#endif
            FocusMotor::startStepper(localAxis, 0);
            static uint32_t dispatchN[4] = {0,0,0,0};
            if (s_axisCmds[ax].pending) {
                dispatchN[ax]++;
                ESP_LOGW(TAG_CO, "DISPATCH #%u ax=%d -> startStepper(%d)", dispatchN[ax], ax, localAxis);
            }
        }
    }

#endif

#ifdef HOME_MOTOR
    // Dispatch pending homing commands
    for (int ax = 0; ax < 4; ax++) {
        if (!s_homingCmds[ax].pending) continue;
        s_homingCmds[ax].pending = false;

        // Map OD axis to local physical axis (same as motor moves)
        int localAxis = localAxisFor(ax);
        if (FocusMotor::getData()[localAxis] == nullptr) {
            ESP_LOGW(TAG_CO, "Homing dispatch: OD-ax%d -> local-ax%d is null; check REMOTE_MOTOR_AXIS_ID", ax, localAxis);
            continue;
        }

        int maxSpeed = s_homingCmds[ax].speed > 0 ? s_homingCmds[ax].speed * 2 : 1000;
        HomeMotor::startHome(localAxis,
            (int)s_homingCmds[ax].timeout,
            (int)s_homingCmds[ax].speed,
            maxSpeed,
            (int)s_homingCmds[ax].direction,
            (int)s_homingCmds[ax].polarity,
            (int)s_homingCmds[ax].endstopRelease,
            0  /* qid */,
            s_homingCmds[ax].hard); // TODO: we need to keep track of the qid to now if its still alive/busy
            // TODO: How about the stop command? We currently ignore it and just let the homing run until completion or timeout. We could add a "isStop" flag to PendingHomingCmd and check it here to allow stopping an ongoing homing operation.
    }
#endif

#ifdef MOTOR_CONTROLLER
    // Dispatch pending hard-limit config/clear commands.
    // Map OD axis -> local physical axis (same as motor moves at #2357 and homing
    // at #2419): the master addresses this slave by its routing sub-index, but the
    // physical stepper AND its endstop always live at REMOTE_MOTOR_AXIS_ID, which is
    // also the only axis checkHardLimits()/evaluateHardLimitForAxis() enforces.
    // Without this remap, a slave whose routing sub-index != REMOTE_MOTOR_AXIS_ID
    // (e.g. motor Y=2, motor Z=3) applied setHardLimit() to an idle OD axis while
    // the real axis kept enforcing the endstop — so disabling hardlimits silently
    // did nothing and the motor still stopped. Motor X (sub-index 1) worked only by
    // coincidence. clearHardLimitTriggered must hit the same physical axis so a
    // tripped/locked-out axis is actually released.
    {
        for (int ax = 0; ax < 4; ax++) {
            if (!s_hardlimitCmds[ax].pending) continue;
            s_hardlimitCmds[ax].pending = false;
            const int localAxis = localAxisFor(ax);
            if (s_hardlimitCmds[ax].isCommand) {
                log_i("Hard-limit CLEAR OD-ax%d -> local-ax%d via CAN", ax, localAxis);
                FocusMotor::clearHardLimitTriggered(localAxis);
            }
            if (s_hardlimitCmds[ax].isConfig) {
                log_i("Hard-limit CONFIG OD-ax%d -> local-ax%d: enabled=%d polarity=%d via CAN",
                         ax, localAxis, (int)s_hardlimitCmds[ax].enabled, (int)s_hardlimitCmds[ax].polarity);
                FocusMotor::setHardLimit(localAxis,
                    s_hardlimitCmds[ax].enabled  != 0,
                    s_hardlimitCmds[ax].polarity != 0);
            }
        }
    }
#endif

#ifdef LASER_CONTROLLER
    // Dispatch pending laser value updates (only fires on value change, see syncRpdoToModules)
    for (int ch = 0; ch < 4; ch++) {
        if (!s_laserCmds[ch].pending) continue;
        s_laserCmds[ch].pending = false;
        log_i("Dispatch laser %d: PWM=%d", ch, (int)s_laserCmds[ch].value);
        LaserController::setLaserVal(ch, (int)s_laserCmds[ch].value);
    }

    // Publish the PWM config so the master's /laser_get can read it over SDO.
    for (int ch = 0; ch < 4; ch++) {
        OD_RAM.x2101_laser_max_value[ch]      = (uint16_t)min(LaserController::getPWMMax(), 65535); // 16-bit res = 65536 saturates
        OD_RAM.x2102_laser_pwm_frequency[ch]  = (uint32_t)LaserController::getPWMFrequency();
        OD_RAM.x2103_laser_pwm_resolution[ch] = (uint8_t)LaserController::getPWMResolution();
    }

    // Apply strobe configuration. Read the OD again here instead of using the
    // poll's snapshot: the master writes delay, width and enable a few ms
    // apart, and a stale snapshot would apply (and write back) an old state.
    // Only values the node changed are written back - enable 0 when refused,
    // clamped delay/width - so an accepted request is never overwritten.
    for (int ch = 0; ch < 4; ch++) {
        if (!s_strobeCmds[ch].pending) continue;
        s_strobeCmds[ch].pending = false;
        const uint8_t  reqEn = OD_RAM.x2107_laser_strobe_enable[ch];
        const uint32_t reqD  = OD_RAM.x2108_laser_strobe_delay_us[ch];
        const uint32_t reqW  = OD_RAM.x2109_laser_strobe_width_us[ch];
        const bool want = reqEn != 0;
        const char* err = nullptr;
        if (!LaserStrobe::configure(ch, want, reqD, reqW, &err))
            log_w("Strobe laser %d refused: %s", ch, err ? err : "?");
        const uint8_t en = LaserStrobe::isStrobing(ch) ? 1 : 0;
        uint32_t d = reqD, w = reqW;
        if (en) { d = LaserStrobe::delayUs(ch); w = LaserStrobe::widthUs(ch); }
        // Cache first, so the poll does not treat the write-back as a new request.
        s_strobeCmds[ch].enable  = en;
        s_strobeCmds[ch].delayUs = d;
        s_strobeCmds[ch].widthUs = w;
        if (en != reqEn) OD_RAM.x2107_laser_strobe_enable[ch]   = en;
        if (d  != reqD)  OD_RAM.x2108_laser_strobe_delay_us[ch] = d;
        if (w  != reqW)  OD_RAM.x2109_laser_strobe_width_us[ch] = w;
    }
#endif
}

#endif // CAN_CONTROLLER_CANOPEN

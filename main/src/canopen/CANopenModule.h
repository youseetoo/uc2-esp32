/**
 * CANopenModule.h
 *
 * CANopenNode integration for UC2.
 * Bridges the CANopenNode Object Dictionary to existing UC2 Module controllers.
 *
 * Only compiled when CAN_CONTROLLER_CANOPEN is defined in the build flags.
 */
#pragma once

#include <Arduino.h>
#include <stdint.h>
#include "cJSON.h"
#include "PinConfig.h"

#ifdef CAN_CONTROLLER_CANOPEN

extern "C" {
#include <CANopen.h>
#include "OD.h"
}

// Cached state of a remote slave, populated by RPDO consumers on the master.
// Read by handleMotorGet / async serial notifications. Zero SDO traffic.
struct RemoteSlaveState {
    int32_t  motorPosition;     // last known position from TPDO
    uint8_t  motorStatus;       // bit 0 = running
    uint8_t  homingStatus;      // last homing phase from TPDO (OD 0x2016): 0=idle,1=homing,2=done,3=timeout
    uint32_t lastUpdateMs;      // millis() when the cache was last written
    bool     seen;              // has this slave EVER pushed a TPDO?
};

class CANopenModule {
public:
    void setup();   // Init TWAI + CANopenNode + start FreeRTOS tasks
    void loop();    // NMT state monitoring, LED indication

    // SDO access (used by master's serial->CAN bridge).
    // The default timeoutMs (250 ms) covers the common case where the slave's
    // OD write handler is a simple in-memory store. For OD entries whose
    // handler does slow work (e.g. esp_ota_begin on the slave erases a flash
    // partition, ~400 ms), the caller must pass a larger timeout.
    static bool writeSDO(uint8_t nodeId, uint16_t index, uint8_t subIndex,
                         uint8_t* data, size_t dataSize,
                         uint32_t timeoutMs = 250);
    static bool readNodeString(uint8_t nodeId, uint16_t index, char* out, size_t outSize);
    // abortCode (optional) as in writeSDODomain.
    static bool readSDO(uint8_t nodeId, uint16_t index, uint8_t subIndex,
                        uint8_t* buf, size_t bufSize, size_t* readSize,
                        uint32_t* abortCode = nullptr);

    // Queue a raw CAN frame at the front of the TX queue (strobed-sweep SYNC).
    static bool sendRawFrameFront(uint32_t id, uint8_t dlc, const uint8_t* data);
    // Queue a raw CAN frame at the back of the TX queue (multi-axis status frames).
    static bool sendRawFrame(uint32_t id, uint8_t dlc, const uint8_t* data);

    // Returns true if the slave at nodeId has been heard from recently
    // (TPDO/heartbeat). For non-motor peripherals always returns true if a
    // route exists. Used to gate fast-fail SDO writes.
    static bool isNodeReachable(uint8_t nodeId);
    // Block until isNodeReachable(nodeId) returns true or timeoutMs elapses.
    // Polls every 50 ms. Returns true on success, false on timeout.
    static bool waitForNodeReachable(uint8_t nodeId, uint32_t timeoutMs);

    // Typed SDO write helpers. timeoutMs defaults to 250 ms; pass a larger
    // value for SDOs whose write handler on the slave is slow.
    static bool writeSDO_u8 (uint8_t nodeId, uint16_t idx, uint8_t sub, uint8_t  v, uint32_t timeoutMs = 250);
    static bool writeSDO_u16(uint8_t nodeId, uint16_t idx, uint8_t sub, uint16_t v, uint32_t timeoutMs = 250);
    static bool writeSDO_u32(uint8_t nodeId, uint16_t idx, uint8_t sub, uint32_t v, uint32_t timeoutMs = 250);
    static bool writeSDO_i32(uint8_t nodeId, uint16_t idx, uint8_t sub, int32_t  v, uint32_t timeoutMs = 250);

    // SDO domain write for arbitrary-length data (segmented/block transfer).
    // abortCode (optional) gets the SDO abort code, 0 when the write went through
    // or never reached the bus.
    static bool writeSDODomain(uint8_t nodeId, uint16_t index, uint8_t subIndex,
                               const uint8_t* data, size_t dataSize,
                               uint32_t* abortCode = nullptr);

    // Streaming SDO download — for large transfers that don't fit in RAM
    // (e.g. OTA firmware images). The caller manages chunk buffering;
    // CANopenModule holds the SDO session open across multiple chunks.
    // The total size is known up front and passed to Begin; each Chunk call
    // appends data; End finalises and closes the session. Only one streaming
    // session can be active at a time. The s_sdoMutex is held for the entire
    // session (taken in Begin, released in End/Abort).
    static bool sdoDownloadBegin(uint8_t nodeId, uint16_t index, uint8_t subIndex,
                                  uint32_t totalSize);
    static bool sdoDownloadChunk(const uint8_t* data, size_t count);
    static bool sdoDownloadEnd();
    static void sdoDownloadAbort();
    // True while a streaming SDO download is in progress.
    static bool sdoDownloadActive();

    static cJSON* get(cJSON* doc);
    static cJSON* act(cJSON* doc);

    static bool isOperational();

    // Emit a UC2 axis-fault EMCY from THIS node (slave). COB-ID 0x80+node-id,
    // manufacturer error code per AxisFault, axis in the error bit, and the
    // signed position error (steps) in the info code. Fire-and-forget: sets the
    // EMCY condition, actual TX happens in CO_process. Safe to call on any role
    // (no-op if CO/em not ready). The master converts inbound EMCY to JSON.
    static void emitAxisEmcy(uint8_t axis, uint8_t fault, int32_t posErrSteps);

    // Remote motor cache — master only.
    // Single-axis satellites: RPDO1-4 listen on the TPDO1 of nodes 10-13
    // (COB 0x18A-0x18D, fixed in OD.c), so slot k = node RPDO_FIRST_NODE + k.
    // Multi-axis satellites: one status frame per axis on COB 0x480+node.
    static constexpr uint8_t REMOTE_SLAVE_SLOTS = 4;
    static constexpr uint8_t RPDO_FIRST_NODE    = 10;
    static constexpr uint8_t MULTI_AXIS_NODES   = 4;
    static RemoteSlaveState s_remoteSlaves[REMOTE_SLAVE_SLOTS];
    // Cached state of the motor axis subAxis on node nodeId (nullptr if unknown).
    static RemoteSlaveState* remoteMotorState(uint8_t nodeId, uint8_t subAxis);
    // Overwrite the cached position (e.g. after an SDO read) without the next
    // feedback tick reverting it.
    static void setRemoteMotorPosition(uint8_t nodeId, uint8_t subAxis, int32_t pos);
    static bool isMultiAxisNode(uint8_t nodeId);
    // The protocol number of a node (serial/Protocol.h); 1: older than the number
    // itself. 0: no answer. Asked once per start of the node.
    static uint8_t protocolOf(uint8_t nodeId);

private:
    static void CAN_ctrl_task(void* arg);
    static void CO_main_task(void* arg);
    static void CO_tmr_task(void* arg);
    static void CO_interrupt_task(void* arg);

    // OD <-> Module sync (called from CO_tmr_task)
    static void syncRpdoToModules();
    static void syncRpdoToModules_slave();
    static void syncRpdoToModules_master();
    static void syncModulesToTpdo();
};

// Global CANopenNode object (same pattern as MWE)
extern CO_t* CO;

// Remote-GPIO helper — master writes x2301 sub `id` (1 or 2) of the GPIO
// slave at nodeId. val ≥ 0 sets the pin level; val < 0 fires a brief pulse.
// Returns true on SDO success.
bool CANopenModule_setRemoteGpio(uint8_t nodeId, uint8_t id, int val);

#endif // CAN_CONTROLLER_CANOPEN

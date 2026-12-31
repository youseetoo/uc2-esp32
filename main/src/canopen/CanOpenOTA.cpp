/**
 * @file CanOpenOTA.cpp
 * @brief CANopen OTA firmware update via SDO domain transfer (slave side)
 *
 * Implements the OD write extension for 0x2F00 (OTA_FIRMWARE_DATA).
 * Each SDO segment is streamed directly to esp_ota_write(), avoiding
 * full-binary RAM buffering.
 *
 * Flow:
 *   1. Master writes firmware size → 0x2F01 (triggers OTA begin)
 *   2. Master writes CRC32        → 0x2F02 (stored for later verification)
 *   3. Master writes firmware data → 0x2F00 (domain / segmented SDO)
 *      onOtaWriteChunk() is called for each segment → esp_ota_write()
 *   4. When the last segment arrives (dataOffset+count >= dataLength),
 *      CRC32 is verified and boot partition is set.
 */

#include "CanOpenOTA.h"
#include "PinConfig.h"

#if defined(CAN_CONTROLLER_CANOPEN) && !defined(CANOPEN_OTA_NO_RECEIVER)

#include "UC2_OD_Indices.h"
#include <CANopen.h>

extern "C" {
#include "OD.h"
}

#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_log.h>
#include <rom/crc.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "OTA_SDO"

// ============================================================================
// Static state
// ============================================================================

static esp_ota_handle_t        s_otaHandle = 0;
static const esp_partition_t*  s_otaPartition = nullptr;
static uint32_t                s_crc32Running = 0;
static uint32_t                s_bytesWritten = 0;
static bool                    s_otaStarted = false;
static uint32_t                s_nextProgressMark      = 64U * 1024U;

// Tracks the millis() time of the last successful onOtaWriteChunk so a
// background task can abort the OTA if the master goes silent mid-transfer.
// Updated from the SDO context; read from the watchdog task.
static volatile uint32_t       s_lastChunkMillis = 0;
// millis() when esp_ota_begin succeeded; used for the KB/s figure in the
// progress log so throughput can be read straight off the slave UART.
static uint32_t                s_otaStartMillis  = 0;

// OTA inactivity timeout: if no chunks arrive for this long, the watchdog
// task aborts the OTA so the slave doesn't stay wedged in "receiving" forever.
// 30 s comfortably exceeds the master's normal inter-chunk gap (~1.5 s) and
// the post-CRC settle time (a few hundred ms).
static constexpr uint32_t      OTA_INACTIVITY_TIMEOUT_MS = 30000;

static OD_extension_t s_otaDataExt;
static OD_extension_t s_otaSizeExt;

// Forward declarations (resetOtaState is defined further down with the
// rest of the internal helpers).
static void resetOtaState();

// ============================================================================
// Probation of a new image
// ============================================================================

static constexpr uint8_t  PROBATION_STARTS  = 3;      // a crash or watchdog reset counts as one
static constexpr uint32_t PROBATION_OK_MS   = 10000;  // still on the bus after this: it stays
static constexpr uint32_t PROBATION_FAIL_MS = 30000;  // not on the bus by then: back

static bool s_onProbation = false;

// Starts of a new image so far, in NVS; 0 = no probation
static uint8_t probationStarts(int set = -1)
{
    Preferences prefs;
    prefs.begin("ota", false);
    if (set == 0) prefs.remove("starts");
    else if (set > 0) prefs.putUChar("starts", set);
    uint8_t n = prefs.getUChar("starts", 0);
    prefs.end();
    return n;
}

static void backToPreviousImage()
{
    s_onProbation = false;
    probationStarts(0);
    // Two app slots: the next one to update holds the image before. The call checks it.
    esp_err_t err = esp_ota_set_boot_partition(esp_ota_get_next_update_partition(NULL));
    if (err != ESP_OK) {
        log_e("no previous image to go back to: 0x%x", err);
        return;
    }
    log_e("new image was not on the CAN bus, going back to the one before");
    esp_restart();
}

void CanOpenOTA::beginProbation()
{
    uint8_t starts = probationStarts();
    if (starts == 0) return;
    if (starts > PROBATION_STARTS) {
        backToPreviousImage();
        return;
    }
    probationStarts(starts + 1);
    s_onProbation = true;
}

void CanOpenOTA::checkProbation(uint32_t lastTxOkMs)
{
    if (!s_onProbation || millis() < PROBATION_OK_MS) return;
    if (lastTxOkMs != 0 && millis() - lastTxOkMs < 3000) { // a heartbeat goes out every second
        s_onProbation = false;
        probationStarts(0);
        log_i("new image is on the CAN bus, it stays");
    } else if (millis() > PROBATION_FAIL_MS) {
        backToPreviousImage();
    }
}

// ============================================================================
// Deferred reboot task — fires after the SDO END_RSP has had time to go out.
// ============================================================================

static void deferredRestartTask(void* arg) {
    // The SDO END_RSP frame the server sent before we return from the OD
    // callback needs ~ms to make it onto the wire and be processed by the
    // master. Give it a comfortable 2 s buffer so the master's
    // sdoDownloadEnd() returns CO_SDO_RT_ok_communicationEnd cleanly before
    // we kill ourselves.
    vTaskDelay(pdMS_TO_TICKS(2000));
    log_i("Deferred OTA reboot now");
    esp_restart();
    // Never reached.
    vTaskDelete(NULL);
}

static void scheduleDeferredRestart() {
    // Low priority is fine — the only thing this task does is sleep then
    // call esp_restart(). 2 KB stack is plenty.
    BaseType_t rc = xTaskCreate(deferredRestartTask, "ota_restart",
                                2048, NULL, 1, NULL);
    if (rc != pdPASS) {
        log_e("Failed to spawn deferred restart task — falling back to inline restart");
        // Inline restart still drops the SDO response, but better than not
        // restarting at all (the OTA flash already committed).
        vTaskDelay(pdMS_TO_TICKS(2000));
        esp_restart();
    }
}

// ============================================================================
// OTA inactivity watchdog — aborts a wedged OTA without external help.
// ============================================================================

static void otaWatchdogTask(void* arg) {
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (!s_otaStarted) continue;
        // s_lastChunkMillis is updated by onOtaWriteChunk; if it goes stale
        // while OTA is "active", the master has disappeared.
        uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        uint32_t last = s_lastChunkMillis;
        if (last != 0 && (now - last) > OTA_INACTIVITY_TIMEOUT_MS) {
            log_w("OTA inactivity timeout (%lu ms since last chunk); aborting",
                  (unsigned long)(now - last));
            // resetOtaState closes the esp_ota handle, clears all state,
            // and returns the slave to an OTA-idle posture so the next
            // /ota_start works without a manual slave reboot.
            resetOtaState();
        }
    }
}

// ============================================================================
// Internal helpers
// ============================================================================

static void resetOtaState() {
    const bool wasActive = s_otaStarted;
    const uint32_t lastBytes = s_bytesWritten;
    if (s_otaStarted && s_otaHandle != 0) {
        esp_ota_abort(s_otaHandle);
    }
    s_otaHandle = 0;
    s_otaPartition = nullptr;
    s_crc32Running = 0;
    s_bytesWritten = 0;
    s_otaStarted = false;
    s_nextProgressMark = 64U * 1024U;
    s_lastChunkMillis = 0;        // disarm the watchdog
    OD_OTA_STATUS = CANOPEN_OTA_IDLE;
    OD_OTA_BYTES_RECEIVED = 0;
    OD_OTA_ERROR_CODE = CANOPEN_OTA_ERR_NONE;
    if (wasActive) {
        log_i("OTA state reset (was active, %lu bytes written)",
              (unsigned long)lastBytes);
    }
}

static void setError(uint8_t errCode) {
    OD_OTA_STATUS = CANOPEN_OTA_ERROR;
    OD_OTA_ERROR_CODE = errCode;
    log_e("OTA error: %d", errCode);
    resetOtaState();
    // Keep error code visible after reset
    OD_OTA_STATUS = CANOPEN_OTA_ERROR;
    OD_OTA_ERROR_CODE = errCode;
}

// ============================================================================
// OD write callback for 0x2F01 (firmware size) — triggers OTA begin
// ============================================================================

static ODR_t onOtaSizeWrite(OD_stream_t* stream, const void* buf,
                            OD_size_t count, OD_size_t* countWritten) {
    // Let CANopenNode write the value to RAM first
    // THIS is on the slave side, so this is called when the master writes to 0x2F01 on the slave.
    // The master is expected to write the firmware size here first, which triggers the OTA process on the slave.
    log_i("onOtaSizeWrite: count=%u", (unsigned)count);
    ODR_t ret = OD_writeOriginal(stream, buf, count, countWritten);
    if (ret != ODR_OK) return ret;

    uint32_t firmwareSize = OD_OTA_FIRMWARE_SIZE;

    if (firmwareSize == 0) {
        // Size 0 = abort/reset
        resetOtaState();
        log_i("OTA reset (size=0)");
        return ODR_OK;
    }

    // Validate size
    if (firmwareSize > 0x140000) {  // 1.25 MB max partition size
        log_e("Invalid OTA size: %lu", (unsigned long)firmwareSize);
        setError(CANOPEN_OTA_ERR_SIZE_TOO_LARGE);
        return ODR_HW;
    }

    // Abort any previous OTA
    log_i("OTA is still active: %s, bytesWritten=%lu. Resetting state for new OTA.",
          s_otaStarted ? "yes" : "no", (unsigned long)s_bytesWritten);
    if (s_otaStarted) {
        log_i("OTA already in progress, aborting and starting new OTA");
        resetOtaState();
    }

    // Find OTA partition
    s_otaPartition = esp_ota_get_next_update_partition(NULL);
    if (s_otaPartition == nullptr) {
        log_e("No OTA partition found");
        setError(CANOPEN_OTA_ERR_NO_PARTITION);
        return ODR_HW;
    }
    // With sequential writes esp_ota_begin no longer erases (and so no longer
    // rejects) an image larger than the partition — check it here.
    if (firmwareSize > s_otaPartition->size) {
        log_e("OTA size %lu exceeds partition %s (%lu)", (unsigned long)firmwareSize,
              s_otaPartition->label, (unsigned long)s_otaPartition->size);
        setError(CANOPEN_OTA_ERR_SIZE_TOO_LARGE);
        return ODR_HW;
    }

    // OTA_WITH_SEQUENTIAL_WRITES: erase each 4 KB sector in esp_ota_write
    // just before it is written, instead of erasing the whole image here.
    // This callback runs inside the SDO server, before the reply to the
    // master's size write: a full-image erase (~1 MB, several seconds, no
    // heartbeats meanwhile) outlasted the master's SDO timeout and made the
    // first OTA attempt fail. Per-sector erases (tens of ms) fit inside the
    // block transfer's 15 s timeout. Valid because onOtaWriteChunk only ever
    // appends.
    esp_err_t err = esp_ota_begin(s_otaPartition, OTA_WITH_SEQUENTIAL_WRITES, &s_otaHandle);
    if (err != ESP_OK) {
        log_e("esp_ota_begin failed: 0x%x", err);
        setError(CANOPEN_OTA_ERR_BEGIN_FAILED);
        return ODR_HW;
    }

    s_crc32Running = 0;
    s_bytesWritten = 0;
    s_otaStarted = true;
    OD_OTA_STATUS = CANOPEN_OTA_RECEIVING;
    OD_OTA_BYTES_RECEIVED = 0;
    OD_OTA_ERROR_CODE = CANOPEN_OTA_ERR_NONE;
    // Arm the inactivity watchdog with "now" as the last-activity reference
    // so it doesn't fire while waiting for the first chunk.
    s_lastChunkMillis = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    s_otaStartMillis  = s_lastChunkMillis;

    log_i("OTA started: size=%lu, partition=%s",
          (unsigned long)firmwareSize, s_otaPartition->label);
    return ODR_OK;
}

// ============================================================================
// OD write callback for 0x2F00 (firmware data domain) — streams to flash
// ============================================================================

static ODR_t onOtaWriteChunk(OD_stream_t* stream, const void* buf,
                             OD_size_t count, OD_size_t* countWritten) {
    if (!s_otaStarted) {
        log_e("OTA data received but OTA not started (write 0x2F01 size first) count=%u",
              (unsigned)count);
        return ODR_DEV_INCOMPAT;
    }

    if (count == 0) {
        // Stack calls us with count=0 to query state; not an error.
        *countWritten = 0;
        return ODR_OK;
    }

    // Write chunk to flash. esp_ota_write also erases the next 4 KB sector
    // whenever the write reaches one (tens of ms, see onOtaSizeWrite). We
    // still avoid logging here on every call —
    // the SDO segment rate is several kHz and per-segment logs over
    // 921600 baud UART would starve the CANopen task and force bus-off.
    esp_err_t err = esp_ota_write(s_otaHandle, buf, count);
    if (err != ESP_OK) {
        log_e("esp_ota_write failed at offset %lu count=%u err=0x%x",
              (unsigned long)s_bytesWritten, (unsigned)count, err);
        setError(CANOPEN_OTA_ERR_WRITE_FAILED);
        return ODR_HW;
    }

    // Update CRC32 incrementally
    s_crc32Running = crc32_le(s_crc32Running, (const uint8_t*)buf, count);
    s_bytesWritten += count;
    *countWritten = count;

    // Update OD status for TPDO reporting
    OD_OTA_BYTES_RECEIVED = s_bytesWritten;

    // Feed the OTA inactivity watchdog. If the master goes silent for
    // OTA_INACTIVITY_TIMEOUT_MS, otaWatchdogTask will resetOtaState() so
    // the next /ota_start can start cleanly without a slave reboot.
    s_lastChunkMillis = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);

    // Throttled progress log: every 64 KB. This callback runs inside the
    // SDO server's block-ACK path, so a log line here delays the ACK and
    // every segment behind it — never log per call.
    if (s_bytesWritten >= s_nextProgressMark) {
        uint32_t elapsedMs = s_lastChunkMillis - s_otaStartMillis;
        log_i("OTA progress: %lu / %lu bytes, %lu KB/s",
              (unsigned long)s_bytesWritten,
              (unsigned long)OD_OTA_FIRMWARE_SIZE,
              (unsigned long)(elapsedMs ? s_bytesWritten / elapsedMs : 0));
        s_nextProgressMark += 64U * 1024U;
    }

    // Detect end-of-transfer.
    //
    // For a domain entry (0x2F00 has dataLength=0 in the OD), the SDO
    // server only fills in stream->dataLength on the FINAL segment via
    // validateAndWriteToOD() — on intermediate buffer flushes (every
    // ~CO_CONFIG_SDO_SRV_BUFFER_SIZE bytes) it stays 0. Comparing against
    // dataLength alone would therefore terminate the transfer on the very
    // first partial flush (~28 bytes for the default 32-byte server FIFO).
    //
    // The master writes OD_OTA_FIRMWARE_SIZE (0x2F01) BEFORE streaming any
    // data, so we use that as the authoritative total and only consult
    // stream->dataLength as a tie-breaker when it is non-zero (which only
    // happens on the very last segment).
    const uint32_t expectedSize  = OD_OTA_FIRMWARE_SIZE;
    const bool     sizeReached   = (expectedSize > 0)
                                   && (s_bytesWritten >= expectedSize);
    const bool     streamFinished = (stream->dataLength > 0)
                                    && ((stream->dataOffset + count)
                                        >= stream->dataLength);
    if (sizeReached || streamFinished) {
        {
            uint32_t totalMs = s_lastChunkMillis - s_otaStartMillis;
            log_i("OTA transfer complete: %lu bytes in %lu ms (%lu KB/s)",
                  (unsigned long)s_bytesWritten, (unsigned long)totalMs,
                  (unsigned long)(totalMs ? s_bytesWritten / totalMs : 0));
        }
        OD_OTA_STATUS = CANOPEN_OTA_VERIFYING;

        // Verify CRC32
        uint32_t expectedCrc = OD_OTA_FIRMWARE_CRC32;
        if (expectedCrc != 0 && s_crc32Running != expectedCrc) {
            log_e("CRC32 mismatch: expected=0x%08lx, got=0x%08lx",
                  (unsigned long)expectedCrc, (unsigned long)s_crc32Running);
            esp_ota_abort(s_otaHandle);
            s_otaHandle = 0;
            s_otaStarted = false;
            setError(CANOPEN_OTA_ERR_CRC_MISMATCH);
            return ODR_HW;
        }
        else{
            log_i("CRC32 verified: 0x%08lx", (unsigned long)s_crc32Running);
        }

        // Commit OTA
        err = esp_ota_end(s_otaHandle);
        s_otaHandle = 0;
        if (err != ESP_OK) {
            log_e("esp_ota_end failed: 0x%x", err);
            s_otaStarted = false;
            setError(CANOPEN_OTA_ERR_COMMIT_FAILED);
            return ODR_HW;
        }

        err = esp_ota_set_boot_partition(s_otaPartition);
        if (err != ESP_OK) {
            log_e("esp_ota_set_boot_partition failed: 0x%x", err);
            s_otaStarted = false;
            setError(CANOPEN_OTA_ERR_COMMIT_FAILED);
            return ODR_HW;
        }

        probationStarts(1);
        OD_OTA_STATUS = CANOPEN_OTA_COMPLETE;
        s_otaStarted = false;
        log_i("OTA complete and verified. Boot partition set to %s",
              s_otaPartition->label);

        // Schedule a deferred reboot. Critically, we DO NOT call
        // esp_restart() inline here — that would kill the slave before the
        // SDO server has a chance to send the END_RSP frame back to the
        // master, leaving the master stuck in sdoDownloadEnd() waiting on
        // a response that will never arrive. The master's IDLE WDT then
        // fires at 5 s and the master panics — exactly the failure we
        // were seeing in field logs. Instead, return ODR_OK now so the
        // SDO server sends the END_RSP, and let the deferred task reboot
        // us 2 s later (plenty of time for the response to hit the wire
        // and the master to clean up its end of the stream).
        scheduleDeferredRestart();

        // Final segment: tell the SDO server the OD variable is complete.
        return ODR_OK;
    }

    // IMPORTANT: return ODR_PARTIAL while more data is expected. Returning
    // ODR_OK before all expectedSize bytes have arrived makes CANopenNode's
    // validateAndWriteToOD() interpret the OD variable as "fully written"
    // and abort the next incoming segment with CO_SDO_AB_DATA_LONG
    // (0x06070012, "Length of service parameter too high").
    // See CO_SDOserver.c lines 575-579 in lib/ESP32_CanOpenNode.
    return ODR_PARTIAL;
}

// ============================================================================
// Public API
// ============================================================================

void CanOpenOTA::registerOdExtensions() {
    // Register write callback for 0x2F00 (firmware data domain)
    OD_entry_t* dataEntry = OD_find(OD, UC2_OD::OTA_FIRMWARE_DATA);
    if (dataEntry) {
        s_otaDataExt.object = nullptr;
        s_otaDataExt.read   = nullptr;  // write-only
        s_otaDataExt.write  = onOtaWriteChunk;
        OD_extension_init(dataEntry, &s_otaDataExt);
        log_i("OTA firmware data OD extension registered (0x2F00)");
    } else {
        log_e("OD entry 0x2F00 not found!");
    }

    // Register write callback for 0x2F01 (firmware size — triggers begin)
    OD_entry_t* sizeEntry = OD_find(OD, UC2_OD::OTA_FIRMWARE_SIZE);
    if (sizeEntry) {
        s_otaSizeExt.object = nullptr;
        s_otaSizeExt.read   = nullptr;
        s_otaSizeExt.write  = onOtaSizeWrite;
        OD_extension_init(sizeEntry, &s_otaSizeExt);
        log_i("OTA firmware size OD extension registered (0x2F01)");
    } else {
        log_e("OD entry 0x2F01 not found!");
    }

    // Initialize status
    OD_OTA_STATUS = CANOPEN_OTA_IDLE;
    OD_OTA_BYTES_RECEIVED = 0;
    OD_OTA_ERROR_CODE = CANOPEN_OTA_ERR_NONE;

    // Spawn the inactivity watchdog. If an OTA is started but no chunks
    // arrive for OTA_INACTIVITY_TIMEOUT_MS, the watchdog calls
    // resetOtaState() so the slave can accept a fresh /ota_start without
    // a manual reboot. One-shot creation — task lives for the lifetime
    // of the slave.
    BaseType_t rc = xTaskCreate(otaWatchdogTask, "ota_wdog",
                                3072, NULL, 1, NULL);
    if (rc != pdPASS) {
        log_e("Failed to spawn OTA watchdog task — aborted OTAs will require manual reboot");
    }
}

#endif // CAN_CONTROLLER_CANOPEN && !CANOPEN_OTA_NO_RECEIVER

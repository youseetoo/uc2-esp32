#pragma once
#include <Arduino.h>
#include "AxisTypes.h"
#include "AxisCalibration.h"
#include "../motor/MotionReport.h"

// ============================================================================
// AxisController — the IAxis-style facade the rest of the firmware talks to
// (design v2, WP1). It maintains a per-axis AxisFeedback every loop and owns
// the encoder backend + calibration record.
//
// UNIT POLICY: every public value is in STEPS. Encoder counts are internal.
// Encoderless axes produce IDENTITY feedback (measuredSteps == commandedSteps,
// positionErrorSteps == 0, mode == OPEN_LOOP) so callers never branch on
// encoder presence.
//
// FastAccelStepper and its RMT/PCNT backend are never touched here.
// ============================================================================

namespace AxisController
{
    // Wire this into setup()/loop() next to the legacy encoder controller.
    void setup();
    void loop();

    // ---- motion, for FocusMotor::command() ---------------------------------
    // Starts a move in the axis's configured mode (OPEN_LOOP/MONITOR/CORRECT/SERVO),
    // or in modeOverride when that is not 0xFF, for this move only ("closedloop").
    // Returns Open, or why the move did not start.
    MotionEnd moveToWithMode(int axis, int32_t targetSteps, int32_t speed, uint8_t modeOverride);
    // How that move ended, now that the motor is at rest (Open: it is still being
    // corrected). False when it ran open loop.
    bool moveEnd(int axis, MotionEnd &end);
    void stop(int axis);

    // ---- additive, optional ------------------------------------------------
    void setMode(int axis, AxisMode mode);
    AxisFeedback getFeedback(int axis);
    void resetAxis(int axis, AxisResetPolicy policy);

    // Run the WP3 calibration routine on `axis` (blocking, on-demand). Returns
    // true and persists the result on success; sets the axis fault on failure.
    bool calibrateAxis(int axis, const AxisCalibrationRoutine::Params &params);
    // Convenience overload using default params + the current microstep setting.
    bool calibrateAxis(int axis);

    // Read-only access to the persisted calibration for host reporting.
    AxisCalibration getCalibration(int axis);

    // Diagnostic sweep: step the axis in `points` equal increments of
    // `stepSize` (forward, then back to the start), sampling the raw encoder
    // count at every stop. Emits the whole table as one JSON event so the host
    // can plot counts-vs-steps and judge linearity / hysteresis / lost counts.
    // Blocking (runs on the caller's task) — request it via requestEncoderTable.
    bool encoderTable(int axis, int points, int32_t stepSize, int32_t speed);

    bool hasEncoder(int axis);

    // ---- deferred requests (safe to call from another task, e.g. the CANopen
    // timer task). They only set a scalar flag; the actual work runs in loop()
    // on the main task, so g_axes is never mutated concurrently. calibrate is
    // blocking and MUST be deferred this way rather than called inline. --------
    void requestMode(int axis, uint8_t mode);
    void requestReset(int axis, uint8_t policy);
    void requestCalibration(int axis);
    void requestEncoderTable(int axis, int points, int32_t stepSize, int32_t speed);
}

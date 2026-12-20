#pragma once
// Stick value -> jog speed, shared by MotorGamePad (Bluetooth pad on the
// master) and JoystickRouter (USB-host bridge). Header only and free of Arduino
// so that test/native/test_joystick_axis.cpp can run it on the host.
//
// No centre is learned. An earlier version stored the first reading after the
// connection as the offset of the stick: held slightly tipped at that moment,
// the axis crept on as soon as the stick sprang back, and (int16 arithmetic)
// value - offset wrapped near full deflection, so one direction ran backwards
// or not at all. The dead zone covers the mechanical centre error of a pad
// instead, and an axis stays off until its stick has been seen at rest once.
#include <cmath>
#include <cstdint>

namespace JoystickAxis
{
    // Sticks report -32768..32767 (8-bit pads: 256 per step).
    // 2560 = 10 of 128 steps = 8 %: a worn DS4 rests up to ~6 steps off centre.
    constexpr int32_t kDeadZone = 2560;
    constexpr int32_t kFullScale = 32767;
    constexpr float kAlpha = 0.40f; // linear below, quadratic above

    inline bool atRest(int32_t raw)
    {
        return raw >= -kDeadZone && raw <= kDeadZone;
    }

    // -1..1: 0 at the edge of the dead zone, +-1 at full deflection, same
    // magnitude for both directions.
    inline float curve(int32_t raw)
    {
        if (atRest(raw))
            return 0.0f;
        const float sign = raw > 0 ? 1.0f : -1.0f;
        int32_t mag = raw > 0 ? raw : -raw;
        if (mag > kFullScale)
            mag = kFullScale;
        const float x = (float)(mag - kDeadZone) / (float)(kFullScale - kDeadZone);
        if (x <= kAlpha)
            return sign * x;
        const float t = (x - kAlpha) / (1.0f - kAlpha);
        return sign * (kAlpha + t * t * (1.0f - kAlpha));
    }

    inline int32_t speed(int32_t raw, float maxSpeed, bool inverted)
    {
        const float v = curve(raw) * maxSpeed;
        return (int32_t)(inverted ? -v : v);
    }

    // Keeps an axis off after (re)connection until its stick was at rest once,
    // so a stick that is held or leaned on while connecting moves nothing.
    struct Gate
    {
        bool armed = false;
        void reset() { armed = false; }
        bool pass(int32_t raw)
        {
            if (!armed && atRest(raw))
                armed = true;
            return armed;
        }
    };
}

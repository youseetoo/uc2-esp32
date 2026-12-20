#pragma once
// Which way was the axis really moving when it touched an end switch?
//
// The hard-limit lockout blocks the direction that ran into the switch. Taking
// the last COMMANDED direction for it fails when the command reverses just
// before the contact (joystick flipped while the axis still brakes, ~80 ms at
// full jog speed): the lockout then points away from the wall, the only way off
// the switch is blocked, the way into the wall is free, and it is persisted.
// So the direction is taken from the step counter at the moment of contact.
// Header only, tested on the host (test/native/test_hard_limit_direction.cpp).
#include <cstdint>

struct HardLimitDirection
{
    // Call once per loop with the live step position, the raw (not yet
    // debounced) switch state, and whether the switch is released for good
    // (debounced), i.e. ready for the next contact.
    void sample(int32_t position, bool rawPressed, bool released)
    {
        if (valid && position != lastPosition)
            motion = position > lastPosition ? 1 : -1;
        lastPosition = position;
        valid = true;

        if (rawPressed && !prevRaw && contact == 0)
            contact = motion; // first touch; later edges are contact bounce
        else if (released)
            contact = 0;
        prevRaw = rawPressed;
    }

    // +1 / -1, or 0 if the axis was never seen moving.
    int8_t atContact() const { return contact; }

private:
    int32_t lastPosition = 0;
    int8_t motion = 0;
    int8_t contact = 0;
    bool valid = false;
    bool prevRaw = false;
};

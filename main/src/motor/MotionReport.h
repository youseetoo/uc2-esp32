#pragma once
#include <stdint.h>

// What a board reports about one motor axis, and how that travels in the status
// byte of its CAN frame (OD 0x2004). Pure C++, tested on the host
// (test/native/test_motion.cpp).

// How a command ended.
enum class MotionEnd : uint8_t
{
    Open = 0, // it runs, or waits to be started
    Reached,  // at the target; homing: at the switch
    Stopped,  // by a Stop
    Limit,    // by an end switch, or not started because it locks this direction
    Timeout,  // homing: no end switch within the time the host gave
    Error,    // it did not get there for another reason
    Replaced  // a newer command took the axis over. Not on the bus: the host's board finds out
};

// The word for the host (DOCS/SERIAL_PROTOCOL.md)
inline const char *motionEndWord(MotionEnd end)
{
    switch (end)
    {
    case MotionEnd::Open: return "open";
    case MotionEnd::Reached: return "reached";
    case MotionEnd::Stopped: return "stopped";
    case MotionEnd::Limit: return "limit";
    case MotionEnd::Timeout: return "timeout";
    case MotionEnd::Replaced: return "replaced";
    default: return "error";
    }
}

struct AxisReport
{
    static constexpr uint8_t ID_OTHER = 0;       // the command came from somebody else (gamepad, bridge board)
    static constexpr uint8_t ID_FIRST = 16;      // ids of the host's board: 16 to 254. Not 1 to 3, boards
    static constexpr uint8_t ID_LAST = 254;      // of protocol 2 send those in the same byte
    static constexpr uint8_t ID_RESTARTED = 255; // no command since the board started

    int32_t position = 0;                  // steps
    uint8_t commandId = ID_RESTARTED;      // of the newest command
    MotionEnd end = MotionEnd::Reached;    // of that command
    bool moving = false;                   // the motor turns, or a command is open
    bool homed = false;                    // since the board started
    int8_t limit = 0;                      // direction an end switch locks: -1, 0 or +1

    // newestId: of the last command this axis was given. While the report is of the one before,
    // nobody knows where the axis is.
    bool standsAt(int32_t place, uint8_t newestId) const
    {
        return commandId == newestId && end != MotionEnd::Open && !moving && position == place;
    }

    // Bit 0 moving, bit 1 free (the board toggles it once a second), bits 2-4
    // end, bits 5-6 limit (1 = plus, 2 = minus), bit 7 homed
    uint8_t status() const
    {
        return (uint8_t)((moving ? 0x01 : 0) | ((uint8_t)end << 2) |
                         (limit > 0 ? 0x20 : limit < 0 ? 0x40 : 0) | (homed ? 0x80 : 0));
    }

    void setStatus(uint8_t s)
    {
        moving = s & 0x01;
        end = (MotionEnd)((s >> 2) & 0x07);
        limit = (s & 0x20) ? 1 : (s & 0x40) ? -1 : 0;
        homed = s & 0x80;
    }
};

// What this board heard last from an axis, its own or one of another board
struct LastReport
{
    AxisReport report;
    uint32_t atMs = 0; // millis() when it came
    bool seen = false; // false: nothing came since this board started
};

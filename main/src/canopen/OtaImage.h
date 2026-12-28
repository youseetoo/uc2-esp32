// Which image may go onto which CAN node. Pure functions, tested on the host
// (test/native/test_ota_image.cpp).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace OtaImage
{
    // Every image carries its own name (UC2_FW_IMAGE) at this offset of the .bin file, right
    // behind ESP-IDF's app description (State.cpp).
    constexpr size_t NAME_OFFSET = 0x120;
    constexpr size_t NAME_SIZE = 64;

    // "esp32_UC2_canopen_slave_motor_release_motY.bin" -> "UC2_canopen_slave_motor", axis 'Y'.
    // _release and _debug are the same board.
    struct Role
    {
        const char *name;
        size_t len;
        char axis; // 0: not built for one axis

        explicit Role(const char *image) : name(image), len(strlen(image)), axis(0)
        {
            if (strncmp(name, "esp32_", 6) == 0)
            {
                name += 6;
                len -= 6;
            }
            cut(".bin");
            const char *axes = "AXYZ";
            for (const char *a = axes; *a && !axis; ++a)
            {
                const char suffix[] = {'_', 'm', 'o', 't', *a, 0};
                if (cut(suffix))
                    axis = *a;
            }
            if (!cut("_release"))
                cut("_debug");
        }

        bool cut(const char *end)
        {
            size_t n = strlen(end);
            if (len < n || strncmp(name + len - n, end, n) != 0)
                return false;
            len -= n;
            return true;
        }
    };

    // The name an image carries, or nullptr when it carries none (built before this check)
    inline const char *nameIn(const uint8_t *image, size_t size)
    {
        if (size < NAME_OFFSET + NAME_SIZE)
            return nullptr;
        const char *name = (const char *)image + NAME_OFFSET;
        return strncmp(name, "esp32_", 6) == 0 && memchr(name, 0, NAME_SIZE) ? name : nullptr;
    }

    // A node takes images of its own role only. A motor image must also be of the node's axis:
    // it brings a node id as default, and a second board with one id takes both off the bus.
    inline bool fits(const char *image, const char *nodeImage, uint8_t nodeId)
    {
        const Role a(image), b(nodeImage);
        if (a.len != b.len || strncmp(a.name, b.name, a.len) != 0)
            return false;
        // Default ids: CAN_ID_MOT_* in PinConfigDefault.h; without an axis it is X
        const uint8_t axisNode = a.axis == 'A' ? 10 : a.axis == 'Y' ? 12 : a.axis == 'Z' ? 13 : 11;
        return a.axis == b.axis || axisNode == nodeId;
    }
}

#pragma once
#include <stdint.h>

// Number of the protocol between host, master and motor boards
// (DOCS/SERIAL_PROTOCOL.md). It goes up with every change that an older host or
// board would get wrong. UC2-REST has the same number as uc2rest.PROTOCOL.
constexpr uint8_t UC2_PROTOCOL = 3;

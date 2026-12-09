/**
 * @file GalvoDAC.h
 * @brief Build-time choice of the galvo DAC and conversion of host coordinates to DAC codes.
 *
 * galvo-interface board:       MCP4822, 12 bit (default)
 * galvo-high-resolution board: DAC8563, 16 bit (-DGALVO_DAC_DAC8563=1)
 *
 * The scanner core works in native DAC codes (0..GalvoCodes::MAX). Hosts send
 * coordinates in 12-bit units unless they say otherwise ("bits" in the JSON
 * command), so ImSwitch and the CAN protocol work unchanged on both boards.
 */

#pragma once

#include <stdint.h>

#if defined(GALVO_DAC_DAC8563) && GALVO_DAC_DAC8563
#include "DAC_DAC8563.h"
using GalvoDAC = DAC_DAC8563;
#else
#include "DAC_MCP4822.h"
using GalvoDAC = DAC_MCP4822;
#endif

namespace GalvoCodes {
constexpr int BITS = GalvoDAC::BITS;
constexpr int API_BITS = 12;                      // default unit of host coordinates
constexpr uint16_t MAX = (uint16_t)((1u << BITS) - 1);
constexpr uint16_t CENTER = (uint16_t)(1u << (BITS - 1));

// Single return statements: the CAN master builds this header as C++11.
constexpr uint32_t clampTo(uint32_t v, uint32_t max) { return v > max ? max : v; }

/** Host value in `bits`-bit units -> DAC code (centre maps to centre exactly). */
constexpr uint16_t fromBits(uint32_t v, int bits = API_BITS) {
    return (uint16_t)clampTo(bits >= BITS ? v >> (bits - BITS) : v << (BITS - bits), MAX);
}

/** DAC code -> host units, rounded. */
constexpr uint32_t toBits(uint16_t code, int bits = API_BITS) {
    return bits >= BITS ? (uint32_t)code << (bits - BITS)
                        : clampTo(((uint32_t)code + (1u << (BITS - bits - 1))) >> (BITS - bits),
                                  (1u << bits) - 1);
}

/** Largest valid host value for `bits`, or 0 if `bits` is not 1..16. */
constexpr uint32_t maxFor(int bits) { return (bits >= 1 && bits <= 16) ? (1u << bits) - 1 : 0; }
}  // namespace GalvoCodes

static_assert(GalvoCodes::fromBits(2048) == GalvoCodes::CENTER, "12-bit centre must be the DAC centre");
static_assert(GalvoCodes::toBits(GalvoCodes::fromBits(4095)) == 4095, "12-bit round trip");
static_assert(GalvoCodes::toBits(GalvoCodes::fromBits(123)) == 123, "12-bit round trip");

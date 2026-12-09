/**
 * @file DAC_DAC8563.h
 * @brief TI DAC8563 dual 16-bit DAC driver (galvo-high-resolution board)
 *
 * Same interface as DAC_MCP4822 (see GalvoDAC.h for the build-time choice).
 * Channel A = X, channel B = Y. 24-bit SPI frames, SPI mode 1 (data taken on
 * the falling SCLK edge), internal 2.5 V reference, gain 1: 0..2.5 V.
 * The board maps this to 4 * VDAC - 5 V per leg, so code 32768 = 0 V.
 */

#pragma once

#include <stdint.h>
#include "driver/spi_master.h"
#include "driver/gpio.h"

class DAC_DAC8563 {
public:
    static constexpr int BITS = 16;
    static constexpr const char* NAME = "DAC8563";

    DAC_DAC8563() = default;
    ~DAC_DAC8563();

    /** Reset the chip, switch on its reference and set gain 1 on both channels. */
    bool init(spi_host_device_t spi_host, int pin_mosi, int pin_sclk,
              int pin_cs, int pin_ldac, int clock_speed_hz = 20000000);
    bool init(int pin_mosi, int pin_sclk, int pin_cs, int pin_ldac,
              int clock_speed_hz = 20000000) {
        return init(SPI2_HOST, pin_mosi, pin_sclk, pin_cs, pin_ldac, clock_speed_hz);
    }
    bool isInitialized() const { return spi_ != nullptr; }

    /**
     * Write a 16-bit code. With an LDAC pin the code waits in the input register
     * until ldacPulse(); without one the output updates at once.
     */
    void write(bool channel_b, uint16_t value);
    inline void setX(uint16_t value) { write(false, value); }
    inline void setY(uint16_t value) { write(true, value); }
    /** Both channels; without an LDAC pin they update together on the second frame. */
    void setXY(uint16_t x, uint16_t y);
    void ldacPulse();

private:
    void frame(uint8_t cmd_addr, uint16_t data);
    spi_device_handle_t spi_ = nullptr;
    int pin_ldac_ = -1;
};

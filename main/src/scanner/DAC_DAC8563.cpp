/**
 * @file DAC_DAC8563.cpp
 * @brief TI DAC8563 dual 16-bit DAC driver, command matrix from datasheet SLAS719E, table 17.
 *
 * Frame: DB23-22 don't care, DB21-19 command, DB18-16 address, DB15-0 data.
 */

#include "DAC_DAC8563.h"
#include "esp_log.h"
#include <cstring>

static const char* TAG = "DAC_DAC8563";

// first byte = (command << 3) | address
static constexpr uint8_t kWriteA        = 0x00;  // write input register A
static constexpr uint8_t kWriteB        = 0x01;  // write input register B
static constexpr uint8_t kWriteUpdA     = 0x18;  // write A and update DAC A
static constexpr uint8_t kWriteUpdB     = 0x19;  // write B and update DAC B
static constexpr uint8_t kWriteBUpdAll  = 0x11;  // write B and update both DACs
static constexpr uint8_t kGain          = 0x02;  // gain register (DB1 = B, DB0 = A; 1 = gain 1)
static constexpr uint8_t kReset         = 0x28;  // DB0 = 1: reset all registers
static constexpr uint8_t kReference     = 0x38;  // DB0 = 1: internal reference on (gain -> 2)

DAC_DAC8563::~DAC_DAC8563()
{
    if (spi_) {
        spi_bus_remove_device(spi_);
        spi_ = nullptr;
    }
}

bool DAC_DAC8563::init(spi_host_device_t spi_host, int pin_mosi, int pin_sclk,
                       int pin_cs, int pin_ldac, int clock_speed_hz)
{
    spi_bus_config_t buscfg = {};
    buscfg.mosi_io_num = pin_mosi;
    buscfg.miso_io_num = -1;
    buscfg.sclk_io_num = pin_sclk;
    buscfg.quadwp_io_num = -1;
    buscfg.quadhd_io_num = -1;
    buscfg.max_transfer_sz = 4096;
    esp_err_t ret = spi_bus_initialize(spi_host, &buscfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(ret));
        return false;
    }

    spi_device_interface_config_t devcfg = {};
    devcfg.clock_speed_hz = clock_speed_hz;  // chip: up to 50 MHz
    devcfg.mode = 1;                         // CPOL 0, CPHA 1: DIN taken on the falling edge
    devcfg.spics_io_num = pin_cs;            // SYNC
    devcfg.queue_size = 1;
    devcfg.flags = SPI_DEVICE_NO_DUMMY;
    ret = spi_bus_add_device(spi_host, &devcfg, &spi_);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI device add failed: %s", esp_err_to_name(ret));
        return false;
    }

    pin_ldac_ = pin_ldac;
    if (pin_ldac_ >= 0) {
        gpio_config_t io = {};
        io.intr_type = GPIO_INTR_DISABLE;
        io.mode = GPIO_MODE_OUTPUT;
        io.pin_bit_mask = (1ULL << pin_ldac_);
        gpio_config(&io);
        gpio_set_level((gpio_num_t)pin_ldac_, 1);  // LDAC acts on the falling edge
    }

    // Order matters: switching the reference on resets both gains to 2.
    frame(kReset, 0x0001);      // all registers to power-on state: outputs at mid-scale
    frame(kReference, 0x0001);  // internal 2.5 V reference on
    frame(kGain, 0x0003);       // gain 1 on A and B: 0..2.5 V
    ESP_LOGI(TAG, "DAC8563 ready: CS=%d SCK=%d SDI=%d LDAC=%d, %d Hz",
             pin_cs, pin_sclk, pin_mosi, pin_ldac, clock_speed_hz);
    return true;
}

void DAC_DAC8563::frame(uint8_t cmd_addr, uint16_t data)
{
    if (!spi_) return;
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.flags = SPI_TRANS_USE_TXDATA;
    t.length = 24;
    t.tx_data[0] = cmd_addr;
    t.tx_data[1] = (uint8_t)(data >> 8);
    t.tx_data[2] = (uint8_t)(data & 0xFF);
    spi_device_polling_transmit(spi_, &t);  // polling: deterministic timing
}

void DAC_DAC8563::write(bool channel_b, uint16_t value)
{
    if (pin_ldac_ >= 0)
        frame(channel_b ? kWriteB : kWriteA, value);
    else
        frame(channel_b ? kWriteUpdB : kWriteUpdA, value);
}

void DAC_DAC8563::setXY(uint16_t x, uint16_t y)
{
    frame(kWriteA, x);
    frame(pin_ldac_ >= 0 ? kWriteB : kWriteBUpdAll, y);
}

void DAC_DAC8563::ldacPulse()
{
    if (pin_ldac_ < 0) return;
    gpio_set_level((gpio_num_t)pin_ldac_, 0);
    __asm__ __volatile__("nop; nop; nop; nop;");
    gpio_set_level((gpio_num_t)pin_ldac_, 1);
}

// The card reader's wiring: SPI1 on GP9 (CS), GP10 (SCK), GP11 (MOSI) and GP28 (MISO).
#include "hardware/spi.h"
#include "pico/stdlib.h"
#include "sd.h"

#define PORT spi1
#define PIN_SELECT 9
#define PIN_CLOCK 10
#define PIN_OUT 11
#define PIN_IN 28
#define FAST_HZ 12500000 // plenty for audio, and kind to loose wires

void sd_port_start(void) {
    spi_init(PORT, 400000);
    gpio_init(PIN_SELECT);
    gpio_put(PIN_SELECT, 1);
    gpio_set_dir(PIN_SELECT, GPIO_OUT);
    gpio_set_function(PIN_CLOCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_OUT, GPIO_FUNC_SPI);
    gpio_set_function(PIN_IN, GPIO_FUNC_SPI);
    gpio_pull_up(PIN_IN); // so that an empty reader reads as ones
}

void sd_port_fast(bool fast) { spi_set_baudrate(PORT, fast ? FAST_HZ : 400000); }

void sd_port_select(bool on) { gpio_put(PIN_SELECT, !on); }

void sd_port_transfer(const uint8_t *out, uint8_t *in, uint32_t size) {
    if (out && in) spi_write_read_blocking(PORT, out, in, size);
    else if (out) spi_write_blocking(PORT, out, size);
    else spi_read_blocking(PORT, 0xFF, in, size);
}

uint32_t sd_port_ms(void) { return to_ms_since_boot(get_absolute_time()); }

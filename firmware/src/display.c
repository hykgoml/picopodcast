// Startup commands follow Pimoroni's driver for this screen (an ST7789):
// https://github.com/pimoroni/pimoroni-pico/blob/main/drivers/st7789/st7789.cpp
#include "display.h"
#include "gfx.h"
#include "hardware/dma.h"
#include "hardware/pwm.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

#define PORT spi0
#define PIN_DATA_COMMAND 16
#define PIN_SELECT 17
#define PIN_CLOCK 18
#define PIN_DATA 19
#define PIN_LIGHT 20
static const uint8_t button_pins[] = {12, 13, 14, 15, 1, 4}; // the last two are louder and quieter
static const uint8_t led_pins[3] = {6, 7, 8};

#define LED_OFF 65535 // always high

static int channel;

static void finish(void) {
    dma_channel_wait_for_finish_blocking((uint)channel);
    while (spi_is_busy(PORT)) tight_loop_contents();
    gpio_put(PIN_SELECT, 1);
}

static void command(uint8_t code, const char *data, size_t length) {
    finish();
    spi_set_format(PORT, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_put(PIN_DATA_COMMAND, 0);
    gpio_put(PIN_SELECT, 0);
    spi_write_blocking(PORT, &code, 1);
    gpio_put(PIN_DATA_COMMAND, 1);
    if (length) spi_write_blocking(PORT, (const uint8_t *)data, length);
}

void display_init(void) {
    for (unsigned i = 0; i < sizeof button_pins; i++) {
        gpio_init(button_pins[i]);
        gpio_pull_up(button_pins[i]);
    }
    for (int i = 0; i < 3; i++) { // the colored light is off when high
        pwm_set_wrap(pwm_gpio_to_slice_num(led_pins[i]), LED_OFF - 1);
        pwm_set_gpio_level(led_pins[i], LED_OFF);
        pwm_set_enabled(pwm_gpio_to_slice_num(led_pins[i]), true);
        gpio_set_function(led_pins[i], GPIO_FUNC_PWM);
    }
    gpio_init(PIN_SELECT);
    gpio_put(PIN_SELECT, 1);
    gpio_set_dir(PIN_SELECT, GPIO_OUT);
    gpio_init(PIN_DATA_COMMAND);
    gpio_set_dir(PIN_DATA_COMMAND, GPIO_OUT);
    gpio_set_function(PIN_LIGHT, GPIO_FUNC_PWM);
    pwm_set_wrap(pwm_gpio_to_slice_num(PIN_LIGHT), 65535);
    pwm_set_gpio_level(PIN_LIGHT, 0);
    pwm_set_enabled(pwm_gpio_to_slice_num(PIN_LIGHT), true);

    spi_init(PORT, 62500000);
    gpio_set_function(PIN_CLOCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_DATA, GPIO_FUNC_SPI);
    channel = dma_claim_unused_channel(true);
    dma_channel_config config = dma_channel_get_default_config((uint)channel);
    channel_config_set_transfer_data_size(&config, DMA_SIZE_16);
    channel_config_set_dreq(&config, spi_get_dreq(PORT, true));
    dma_channel_configure((uint)channel, &config, &spi_get_hw(PORT)->dr, gfx_screen, 0, false);

#define COMMAND(code, data) command(code, data, sizeof data - 1)
    COMMAND(0x01, ""); // reset
    sleep_ms(150);
    COMMAND(0x35, "");
    COMMAND(0x3A, "\x05"); // 16 bits per pixel
    COMMAND(0xB2, "\x0c\x0c\x00\x33\x33");
    COMMAND(0xC0, "\x2c");
    COMMAND(0xC2, "\x01");
    COMMAND(0xC3, "\x12");
    COMMAND(0xC4, "\x20");
    COMMAND(0xD0, "\xa4\xa1");
    COMMAND(0xC6, "\x0f");
    COMMAND(0xB0, "\x00\xc0");
    COMMAND(0xB7, "\x35");
    COMMAND(0xBB, "\x1f");
    COMMAND(0xE0, "\xD0\x08\x11\x08\x0C\x15\x39\x33\x50\x36\x13\x14\x29\x2D");
    COMMAND(0xE1, "\xD0\x08\x10\x08\x06\x06\x39\x44\x51\x0B\x16\x14\x2F\x31");
    COMMAND(0x21, ""); // the panel shows colors inverted otherwise
    COMMAND(0x11, ""); // wake
    COMMAND(0x29, ""); // on
    sleep_ms(100);
    COMMAND(0x2A, "\x00\x00\x01\x3F"); // columns 0 to 319
    COMMAND(0x2B, "\x00\x00\x00\xEF"); // rows 0 to 239
    COMMAND(0x36, "\x70");             // landscape, buttons A and B on the left
#undef COMMAND
    finish();
}

bool display_busy(void) { return dma_channel_is_busy((uint)channel) || spi_is_busy(PORT); }

void display_send(void) {
    command(0x2C, NULL, 0);
    while (spi_is_busy(PORT)) tight_loop_contents();
    spi_set_format(PORT, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    dma_channel_set_read_addr((uint)channel, gfx_screen, false);
    dma_channel_set_trans_count((uint)channel, SCREEN_W * SCREEN_H, true);
}

void display_light(int percent) {
    pwm_set_gpio_level(PIN_LIGHT, (uint16_t)(percent * percent * 65535 / 10000)); // sight is not linear
}

void display_led(light_t color, int level) {
    // How much of the time red, green and blue are lit, out of 65,535, at the high level.
    // Green looks far brighter than the others, so it gets less.
    static const uint16_t colors[LIGHTS][3] = {
        [LIGHT_BLUE] = {0, 0, 12000}, [LIGHT_GREEN] = {0, 6000, 0}, [LIGHT_ORANGE] = {12000, 3000, 0}};
    for (int i = 0; i < 3; i++) {
        int lit = level == 0 ? 0 : level == 1 ? colors[color][i] / 8 : colors[color][i];
        pwm_set_gpio_level(led_pins[i], (uint16_t)(LED_OFF - lit));
    }
}

bool display_button(int key) { return !gpio_get(button_pins[key]); }

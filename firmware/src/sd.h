// Reads and writes an SD card in its simple (SPI) mode.
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool sd_start(void); // finds a card and gets it ready; call again after a failure
// These return false if the card failed or was taken out. After that nothing works
// until sd_start, so a card swapped for another is never written to by mistake.
bool sd_read(uint32_t sector, uint8_t *to, uint32_t count);
bool sd_write(uint32_t sector, const uint8_t *from, uint32_t count);
bool sd_flush(void); // waits until everything is stored
bool sd_ready(void); // started and not failed since
uint32_t sd_sectors(void); // its size, or 0 if it does not say
bool sd_check(void); // asks the card whether it is still there

// Provided by sd_port.c on the player and by a pretend card in the tests
void sd_port_start(void);
void sd_port_fast(bool fast); // 400 kHz until the card is ready
void sd_port_select(bool on);
void sd_port_transfer(const uint8_t *out, uint8_t *in, uint32_t size); // either may be NULL
uint32_t sd_port_ms(void);

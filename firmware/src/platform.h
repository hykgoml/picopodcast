// The few things the player's logic needs from the Pico itself.
#pragma once
#include <stdbool.h>
#include <stdint.h>

uint32_t platform_ms(void);
// Small records kept in the Pico's own flash. Writing pauses everything briefly, so do it rarely.
bool platform_load(uint32_t tag, void *to, int size); // false if absent or a different size
bool platform_computer(void); // a computer is at the other end of the USB cable
uint32_t platform_memory(void); // bytes free
extern const char *const platform_built; // "Dec 25 2026 14:02:33"
void platform_idle(void);     // a very short rest, on the second core
void platform_save(uint32_t tag, const void *from, int size);

// The few things the player's logic needs from the Pico itself.
#pragma once
#include <stdbool.h>
#include <stdint.h>

uint32_t platform_ms(void);
// Small records kept in the Pico's own flash. Writing pauses everything briefly, so do it rarely.
bool platform_load(uint32_t tag, void *to, int size); // false if absent or a different size
void platform_save(uint32_t tag, const void *from, int size);

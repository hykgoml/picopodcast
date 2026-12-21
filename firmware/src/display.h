// The Pimoroni Pico Display Pack 2.0: screen, backlight and four buttons,
// plus two volume buttons wired to the Pico.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "light.h"

void display_init(void);
bool display_busy(void);             // still sending the last picture
void display_send(void);             // sends gfx_screen in the background, taking about 20 ms
void display_light(int percent);     // 0 is off
void display_led(light_t color, int level); // level 0 is off, 1 low, 2 high
bool display_button(int key);        // whether it is down; A, B, X, Y, louder, quieter

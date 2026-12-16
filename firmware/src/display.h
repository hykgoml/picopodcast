// The Pimoroni Pico Display Pack 2.0: screen, backlight and four buttons.
#pragma once
#include <stdbool.h>
#include <stdint.h>

void display_init(void);
bool display_busy(void);             // still sending the last picture
void display_send(void);             // sends gfx_screen in the background, taking about 20 ms
void display_light(int percent);     // 0 is off
bool display_button(int key);        // whether it is down; 0 to 3 are A, B, X and Y

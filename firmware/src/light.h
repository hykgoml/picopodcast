// Decides what the colored light beside the screen shows. Knows nothing about the hardware.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { LIGHT_OFF, LIGHT_BLUE, LIGHT_GREEN, LIGHT_ORANGE, LIGHTS } light_t;

typedef struct {
    bool card_trouble; // missing or cannot be read
    bool looking;      // for the earbuds
    bool connected;
    bool playing;
    bool screen_on;
} light_facts_t;

light_t light_now(light_facts_t facts, uint32_t now_ms); // call often

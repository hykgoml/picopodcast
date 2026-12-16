// The headphones this player is paired with, most recently used first.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define KNOWN_MAX 8
#define KNOWN_NAME 32

typedef struct {
    uint8_t addr[6];
    char name[KNOWN_NAME]; // empty if not known
} known_device_t;

typedef struct {
    uint32_t count;
    known_device_t devices[KNOWN_MAX];
} known_t;

int known_find(const known_t *known, const uint8_t addr[6]); // -1 if absent
// Move a device to the front, adding it if needed. A null or empty name keeps the old one.
// Returns true if the oldest device was dropped to make room; its address goes in dropped.
bool known_use(known_t *known, const uint8_t addr[6], const char *name, uint8_t dropped[6]);
bool known_append(known_t *known, const uint8_t addr[6]); // at the end; false if full
void known_remove(known_t *known, int index);
bool known_valid(const known_t *known, int size); // checks a record read from flash

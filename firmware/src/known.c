#include "known.h"
#include <string.h>

int known_find(const known_t *known, const uint8_t addr[6]) {
    for (uint32_t i = 0; i < known->count; i++)
        if (memcmp(known->devices[i].addr, addr, 6) == 0) return (int)i;
    return -1;
}

void known_remove(known_t *known, int index) {
    if (index < 0 || (uint32_t)index >= known->count) return;
    known->count--;
    memmove(&known->devices[index], &known->devices[index + 1],
            (known->count - (uint32_t)index) * sizeof(known_device_t));
}

bool known_append(known_t *known, const uint8_t addr[6]) {
    if (known->count == KNOWN_MAX) return false;
    known_device_t *device = &known->devices[known->count++];
    memset(device, 0, sizeof *device);
    memcpy(device->addr, addr, 6);
    return true;
}

bool known_use(known_t *known, const uint8_t addr[6], const char *name, uint8_t dropped[6]) {
    known_device_t device = {0};
    bool full = false;
    memcpy(device.addr, addr, 6);
    int index = known_find(known, addr);
    if (index >= 0) {
        device = known->devices[index];
        known_remove(known, index);
    } else if (known->count == KNOWN_MAX) {
        memcpy(dropped, known->devices[KNOWN_MAX - 1].addr, 6);
        known->count--;
        full = true;
    }
    if (name && name[0]) {
        memset(device.name, 0, sizeof device.name);
        strncpy(device.name, name, KNOWN_NAME - 1);
    }
    memmove(&known->devices[1], &known->devices[0], known->count * sizeof(known_device_t));
    known->devices[0] = device;
    known->count++;
    return full;
}

bool known_valid(const known_t *known, int size) {
    if (size != (int)sizeof *known || known->count > KNOWN_MAX) return false;
    for (uint32_t i = 0; i < known->count; i++)
        if (memchr(known->devices[i].name, 0, KNOWN_NAME) == NULL) return false;
    return true;
}

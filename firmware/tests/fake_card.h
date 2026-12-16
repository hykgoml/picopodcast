#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool present;
    bool old;      // a small card from before 2006, which counts in bytes
    int cut_after; // the power goes after this many more sectors are written; -1 is never
    int mistakes;  // one sector in this many is garbled; 0 is none
    uint32_t reads, writes;
} fake_t;
extern fake_t fake;

void fake_open(const char *image);
void fake_power(void); // off and on again

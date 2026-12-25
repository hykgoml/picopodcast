#include "usb_card.h"
#include <stdatomic.h>
#include <string.h>
#include "platform.h"
#include "sd.h"

#define SECTOR 512
#define SPACE (USB_CARD_SPACE / SECTOR) // sectors; a power of two
#define READ_MOST 16 // sectors at a time, so that the first ones are not kept waiting

static uint8_t *space;
static uint32_t sectors, places[SPACE]; // where each waiting sector is to be written
static bool read_only, used, ejected;
static uint32_t written;
static volatile bool open, stopping;

// The queue: counts of sectors put in and taken out. When writing, the main core puts in
// and the second takes out; when reading, the other way round. To change between them, or
// to read from another place, the main core asks, and keeps off until the second has done it.
static volatile uint32_t in, out, asked, done;
static volatile bool reading, ahead; // ahead: read on past what was asked for
static volatile uint32_t read_from, read_count;

static void barrier(void) { atomic_thread_fence(memory_order_seq_cst); }

void usb_card_start(uint8_t *with, bool only_reading) {
    space = with;
    read_only = only_reading;
    sectors = sd_sectors();
    used = ejected = stopping = reading = ahead = false;
    written = in = out = asked = done = 0;
    barrier();
    open = sectors > 0;
}

void usb_card_stop(void) { stopping = true; }
bool usb_card_open(void) { return open && !stopping; }
bool usb_card_read_only(void) { return read_only; }
bool usb_card_used(void) { return used; }
bool usb_card_ejected(void) { return ejected; }
uint32_t usb_card_sectors(void) { return usb_card_open() ? sectors : 0; }
uint32_t usb_card_written_kb(void) { return written / 2; }

bool usb_card_stored(void) { return !open || (asked == done && (reading || in == out)); }

void usb_card_eject(void) {
    ejected = true;
    stopping = true;
}

static bool allowed(uint32_t sector, uint32_t size) {
    return usb_card_open() && size && size % SECTOR == 0 && sector < sectors && size / SECTOR <= sectors - sector;
}

static void ask(bool to_read, uint32_t sector, uint32_t count) {
    reading = to_read;
    ahead = false;
    read_from = sector;
    read_count = count;
    barrier();
    asked++;
}

int32_t usb_card_read(uint32_t sector, uint8_t *to, uint32_t size) {
    uint32_t count = size / SECTOR;
    if (!allowed(sector, size)) return -1;
    used = true;
    if (asked != done) return 0;
    barrier();
    if (!reading || sector != read_from + out) {
        ask(true, sector, count);
        return 0;
    }
    if (out >= read_count) ahead = true; // it is reading in order, so carry on before it asks
    uint32_t ready = in - out;
    barrier();
    if (count > ready) count = ready;
    for (uint32_t i = 0; i < count; i++) memcpy(to + i * SECTOR, space + (out + i) % SPACE * SECTOR, SECTOR);
    barrier();
    out += count;
    return (int32_t)(count * SECTOR);
}

int32_t usb_card_write(uint32_t sector, const uint8_t *from, uint32_t size) {
    uint32_t count = size / SECTOR;
    if (read_only || !allowed(sector, size)) return -1;
    if (asked != done) return 0;
    barrier();
    if (reading) {
        ask(false, 0, 0);
        return 0;
    }
    uint32_t room = SPACE - (in - out);
    barrier();
    if (count > room) count = room;
    for (uint32_t i = 0; i < count; i++) {
        memcpy(space + (in + i) % SPACE * SECTOR, from + i * SECTOR, SECTOR);
        places[(in + i) % SPACE] = sector + i;
    }
    barrier();
    in += count;
    written += count;
    return (int32_t)(count * SECTOR);
}

// The second core

static bool write_some(void) { // as many as follow each other, which is much faster
    uint32_t at = out % SPACE, waiting = in - out, count = 1;
    barrier();
    while (count < waiting && at + count < SPACE && places[at + count] == places[at] + count) count++;
    if (!sd_write(places[at], space + at * SECTOR, count)) return false;
    barrier();
    out += count;
    return true;
}

static bool read_some(uint32_t count) {
    uint32_t at = in % SPACE;
    if (count > READ_MOST) count = READ_MOST;
    if (count > SPACE - at) count = SPACE - at;
    if (!sd_read(read_from + in, space + at * SECTOR, count)) return false;
    barrier();
    in += count;
    return true;
}

int usb_card_serve(void) {
    bool good = open, was_reading = false;
    while (good) {
        bool last = stopping; // looked at first, so that nothing slips in after the last look
        barrier();
        if (!was_reading && in != out) {
            good = write_some();
        } else if (asked != done) {
            barrier();
            was_reading = reading;
            in = out = 0;
            barrier();
            done = asked;
        } else if (last) {
            break;
        } else if (was_reading) {
            uint32_t limit = ahead ? sectors - read_from : read_count, count = limit - in, room = SPACE - (in - out);
            if (count > room) count = room;
            if (count) good = read_some(count);
            else platform_idle();
        } else {
            platform_idle();
        }
    }
    good = good && sd_flush();
    open = false;
    return good;
}

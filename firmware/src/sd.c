// Follows the SD Physical Layer Simplified Specification, chapter 7 (SPI mode).
#include "sd.h"
#include <stddef.h>

#define SECTOR 512
#define TRIES 3
#define READ_MS 300
#define WRITE_MS 1000
#define START_MS 1500

static bool ready, by_sector; // older cards count in bytes

static uint8_t swap(uint8_t out) {
    uint8_t in;
    sd_port_transfer(&out, &in, 1);
    return in;
}

static uint8_t crc7(const uint8_t *data, int size) {
    uint8_t crc = 0;
    for (int i = 0; i < size; i++)
        for (int bit = 7; bit >= 0; bit--) {
            uint8_t in = (uint8_t)((data[i] >> bit & 1) ^ (crc >> 6 & 1));
            crc = (uint8_t)((crc << 1 & 0x7F) ^ (in ? 0x09 : 0));
        }
    return crc;
}

static uint16_t crc16(const uint8_t *data, int size) {
    uint16_t crc = 0;
    for (int i = 0; i < size; i++) {
        crc = (uint16_t)(crc >> 8 | crc << 8);
        crc ^= data[i];
        crc ^= (crc & 0xFF) >> 4;
        crc ^= (uint16_t)(crc << 12);
        crc ^= (uint16_t)((crc & 0xFF) << 5);
    }
    return crc;
}

static bool wait_idle(uint32_t ms) { // the card holds the line low while it is busy
    uint32_t began = sd_port_ms();
    do {
        if (swap(0xFF) == 0xFF) return true;
    } while (sd_port_ms() - began < ms);
    return false;
}

static void release(void) {
    sd_port_select(false);
    swap(0xFF); // the card lets go of the line on the next clock
}

// Sends a command and leaves the card selected. Returns its answer, or 0xFF.
static uint8_t command(uint8_t code, uint32_t argument) {
    uint8_t frame[6] = {(uint8_t)(0x40 | code), (uint8_t)(argument >> 24), (uint8_t)(argument >> 16),
                        (uint8_t)(argument >> 8), (uint8_t)argument, 0};
    frame[5] = (uint8_t)(crc7(frame, 5) << 1 | 1);
    sd_port_select(true);
    if (code != 0 && code != 12 && !wait_idle(WRITE_MS)) return 0xFF;
    sd_port_transfer(frame, NULL, sizeof frame);
    if (code == 12) swap(0xFF); // a leftover byte of data
    for (int i = 0; i < 10; i++) {
        uint8_t answer = swap(0xFF);
        if (!(answer & 0x80)) return answer;
    }
    return 0xFF;
}

static uint8_t simple(uint8_t code, uint32_t argument) {
    uint8_t answer = command(code, argument);
    release();
    return answer;
}

static bool begin(void) {
    sd_port_start();
    sd_port_fast(false);
    sd_port_select(false);
    for (int i = 0; i < 10; i++) swap(0xFF); // at least 74 clocks to wake it
    uint8_t answer = 0xFF;
    for (int i = 0; i < 10 && answer != 1; i++) answer = simple(0, 0);
    if (answer != 1) return false;
    answer = command(8, 0x1AA);
    bool newer = answer == 1;
    if (newer) {
        uint8_t reply[4];
        for (int i = 0; i < 4; i++) reply[i] = swap(0xFF);
        if ((reply[2] & 0x0F) != 1 || reply[3] != 0xAA) newer = false, answer = 0xFF;
    }
    release();
    if (answer == 0xFF) return false;
    if (simple(59, 1) > 1) return false; // check data for errors from now on
    uint32_t began = sd_port_ms();
    do {
        simple(55, 0);
        answer = simple(41, newer ? 0x40000000 : 0);
        if (sd_port_ms() - began > START_MS) return false;
    } while (answer == 1);
    if (answer != 0) return false;
    by_sector = false;
    if (newer) {
        answer = command(58, 0);
        uint8_t reply[4];
        for (int i = 0; i < 4; i++) reply[i] = swap(0xFF);
        release();
        if (answer != 0) return false;
        by_sector = reply[0] & 0x40;
    }
    if (simple(16, SECTOR) != 0) return false;
    sd_port_fast(true);
    return true;
}

bool sd_start(void) {
    ready = begin();
    if (!ready) release();
    return ready;
}

bool sd_ready(void) { return ready; }

static bool receive(uint8_t *to) {
    uint32_t began = sd_port_ms();
    uint8_t token;
    while ((token = swap(0xFF)) == 0xFF)
        if (sd_port_ms() - began > READ_MS) return false;
    if (token != 0xFE) return false;
    sd_port_transfer(NULL, to, SECTOR);
    uint16_t crc = (uint16_t)(swap(0xFF) << 8);
    crc |= swap(0xFF);
    return crc == crc16(to, SECTOR);
}

static bool read_once(uint32_t sector, uint8_t *to, uint32_t count) {
    bool good = command(count > 1 ? 18 : 17, by_sector ? sector : sector * SECTOR) == 0;
    for (uint32_t i = 0; good && i < count; i++) good = receive(to + i * SECTOR);
    if (count > 1) {
        command(12, 0);
        good = wait_idle(READ_MS) && good;
    }
    release();
    return good;
}

static bool write_once(uint32_t sector, const uint8_t *from) {
    bool good = false;
    if (command(24, by_sector ? sector : sector * SECTOR) == 0) {
        uint16_t crc = crc16(from, SECTOR);
        swap(0xFF);
        swap(0xFE);
        sd_port_transfer(from, NULL, SECTOR);
        swap((uint8_t)(crc >> 8));
        swap((uint8_t)crc);
        good = (swap(0xFF) & 0x1F) == 5;
        good = wait_idle(WRITE_MS) && good;
        if (good) { // whether it was really stored
            good = command(13, 0) == 0;
            good = swap(0xFF) == 0 && good;
        }
    }
    release();
    return good;
}

bool sd_check(void) {
    if (!ready) return false;
    uint8_t answer = command(13, 0), more = swap(0xFF);
    release();
    if (answer != 0 || more != 0) ready = false;
    return ready;
}

bool sd_read(uint32_t sector, uint8_t *to, uint32_t count) {
    for (int i = 0; ready && i < TRIES; i++)
        if (read_once(sector, to, count)) return true;
    ready = false;
    return false;
}

bool sd_write(uint32_t sector, const uint8_t *from, uint32_t count) {
    for (uint32_t at = 0; at < count; at++) {
        bool good = false;
        for (int i = 0; ready && !good && i < TRIES; i++) good = write_once(sector + at, from + at * SECTOR);
        if (!good) {
            ready = false;
            return false;
        }
    }
    return ready;
}

bool sd_flush(void) {
    if (!ready) return false;
    sd_port_select(true);
    ready = wait_idle(WRITE_MS);
    release();
    return ready;
}

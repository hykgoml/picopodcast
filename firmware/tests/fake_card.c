// A pretend SD card that speaks the real one's language, with an image file for its
// contents. It can lose power, make mistakes, be pulled out, or be an old model.
#include "fake_card.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sd.h"

fake_t fake = {.present = true, .cut_after = -1};
static FILE *image;
static uint32_t sectors, clock_ms;

static bool selected, idle = true, checked, app_command, streaming, acmd41_seen;
static int starting;
static uint8_t frame[6];
static int framed;
static uint8_t answer[600];
static int answer_size, answer_at;
static uint32_t stream_sector;
static int busy;
static int receiving = -1; // bytes of a block received, or -1; -2 waiting for its start
static uint8_t block[514];
static uint32_t write_sector;
static bool writing_many;

void fake_open(const char *path) {
    if (image) fclose(image);
    image = fopen(path, "r+b");
    assert(image);
    fseek(image, 0, SEEK_END);
    sectors = (uint32_t)(ftell(image) / 512);
    fake_power();
}

void fake_power(void) {
    selected = checked = app_command = streaming = acmd41_seen = writing_many = false;
    idle = true;
    framed = answer_size = answer_at = busy = 0;
    receiving = -1;
    starting = 3;
}

static uint8_t crc7(const uint8_t *data, int size) { // written differently from the driver's, on purpose
    uint32_t crc = 0;
    for (int i = 0; i < size * 8; i++) {
        crc = crc << 1 | (data[i / 8] >> (7 - i % 8) & 1);
        if (crc & 0x80) crc ^= 0x89;
    }
    for (int i = 0; i < 7; i++) {
        crc <<= 1;
        if (crc & 0x80) crc ^= 0x89;
    }
    return (uint8_t)crc;
}

static uint16_t crc16(const uint8_t *data, int size) {
    uint32_t crc = 0;
    for (int i = 0; i < size * 8 + 16; i++) {
        crc = crc << 1 | (i < size * 8 ? data[i / 8] >> (7 - i % 8) & 1 : 0);
        if (crc & 0x10000) crc ^= 0x11021;
    }
    return (uint16_t)crc;
}

static void say(uint8_t byte) { answer[answer_size++] = byte; }

static void say_sector(uint32_t sector) {
    say(0xFF);
    say(0xFF);
    if (sector >= sectors) {
        say(0x08); // out of range
        return;
    }
    say(0xFE);
    uint8_t *data = answer + answer_size;
    fseek(image, (long)sector * 512, SEEK_SET);
    assert(fread(data, 1, 512, image) == 512);
    uint16_t crc = crc16(data, 512);
    answer_size += 512;
    say((uint8_t)(crc >> 8));
    say((uint8_t)crc);
    fake.reads++;
    if (fake.mistakes && rand() % fake.mistakes == 0) data[rand() % 512] ^= 0x10;
}

static void run(void) {
    uint8_t code = frame[0] & 0x3F;
    uint32_t argument = (uint32_t)frame[1] << 24 | (uint32_t)frame[2] << 16 | (uint32_t)frame[3] << 8 | frame[4];
    bool good_crc = frame[5] == (crc7(frame, 5) << 1 | 1);
    bool app = app_command;
    app_command = false;
    answer_size = answer_at = 0;
    if (code == 12) {
        streaming = writing_many = false;
        receiving = -1;
        say(0x7F); // the leftover byte; not an answer
        say(0xFF);
        say(0);
        busy = 3;
        return;
    }
    if (code != 0 && idle && starting == 3 && !acmd41_seen && !checked && code != 8 && code != 59 && code != 55) {
        say(0xFF); // not started: stays silent
        return;
    }
    say(0xFF); // thinking
    uint8_t status = idle ? 1 : 0;
    if ((checked || code == 0 || code == 8) && !good_crc) {
        say(status | 0x08);
        return;
    }
    uint32_t sector = fake.old ? argument / 512 : argument;
    switch (code) {
    case 0: fake_power(); selected = true; answer_size = 0; say(0xFF); say(1); break;
    case 8:
        if (fake.old) say(status | 4);
        else { say(status); say(0); say(0); say(argument >> 8 & 0xF); say((uint8_t)argument); }
        break;
    case 59: checked = argument & 1; say(status); break;
    case 55: app_command = true; say(status); break;
    case 41:
        if (!app || (!fake.old && !(argument & 0x40000000))) { say(status | 4); break; }
        acmd41_seen = true;
        if (starting-- <= 0) idle = false;
        say(idle ? 1 : 0);
        break;
    case 58: say(status); say(fake.old ? 0x80 : 0xC0); say(0xFF); say(0x80); say(0); break;
    case 16: say(argument == 512 ? status : 0x40); break;
    case 9: { // a description with its size
        uint8_t d[16] = {fake.old ? 0 : 0x40, 0, 0, 0, 0, 9};
        assert(sectors % 1024 == 0);
        uint32_t size = sectors / (fake.old ? 512 : 1024) - 1;
        if (fake.old) d[6] = size >> 10 & 3, d[7] = (uint8_t)(size >> 2), d[8] = (uint8_t)(size << 6), d[9] = 3, d[10] = 0x80;
        else d[7] = size >> 16 & 0x3F, d[8] = (uint8_t)(size >> 8), d[9] = (uint8_t)size;
        uint16_t crc = crc16(d, 16);
        say(0); say(0xFF); say(0xFE);
        for (int i = 0; i < 16; i++) say(d[i]);
        say((uint8_t)(crc >> 8)); say((uint8_t)crc);
        break;
    }
    case 13: say(status); say(0); break;
    case 17: say(idle ? 5 : 0); if (!idle) say_sector(sector); break;
    case 18: say(idle ? 5 : 0); if (!idle) { streaming = true; stream_sector = sector; } break;
    case 24:
    case 25:
        if (idle || sector >= sectors) { say(0x40); break; }
        say(0);
        write_sector = sector;
        writing_many = code == 25;
        receiving = -2;
        break;
    default: say(status | 4);
    }
}

static uint8_t clocked(uint8_t in) {
    static uint32_t bytes;
    if (++bytes % 100 == 0) clock_ms++;
    if (!fake.present || !selected) return 0xFF;
    uint8_t out = 0xFF;
    if (answer_at < answer_size) {
        out = answer[answer_at++];
    } else if (streaming) {
        answer_size = answer_at = 0;
        say_sector(stream_sector++);
        out = answer[answer_at++];
    } else if (busy > 0) {
        busy--;
        return 0;
    }
    if (receiving == -2) {
        if (in == (writing_many ? 0xFC : 0xFE)) receiving = 0;
        if (writing_many && in == 0xFD) receiving = -1, writing_many = false, busy = 21; // one byte before it shows
        if (receiving != -2 || in == 0xFF) return out;
    } else if (receiving >= 0) {
        block[receiving++] = in;
        if (receiving == 514) {
            receiving = writing_many ? -2 : -1;
            answer_size = answer_at = 0;
            bool good = crc16(block, 512) == (block[512] << 8 | block[513]);
            if (fake.mistakes && rand() % fake.mistakes == 0) good = false;
            say(good ? 0xE5 : 0xEB);
            busy = 20;
            if (good && fake.cut_after == 0) { // the power goes
                fake.present = false;
                return 0xFF;
            }
            if (good) {
                if (fake.cut_after > 0) fake.cut_after--;
                assert(write_sector < sectors);
                fseek(image, (long)write_sector++ * 512, SEEK_SET);
                fwrite(block, 1, 512, image);
                fflush(image);
                fake.writes++;
            }
        }
        return 0xFF;
    }
    if (framed > 0 || (in & 0xC0) == 0x40) {
        frame[framed++] = in;
        if (framed == 6) {
            framed = 0;
            run();
        }
    }
    return out;
}

void sd_port_start(void) {}
void sd_port_fast(bool fast) { if (fast) assert(!idle); }
void sd_port_select(bool on) {
    selected = on;
    if (!on) framed = 0;
}
void sd_port_transfer(const uint8_t *out, uint8_t *in, uint32_t size) {
    for (uint32_t i = 0; i < size; i++) {
        uint8_t got = clocked(out ? out[i] : 0xFF);
        if (in) in[i] = got;
    }
}
uint32_t sd_port_ms(void) { return clock_ms; }

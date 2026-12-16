// Decodes the MP3 files the Mac app makes: 44.1 kHz, constant bit rate.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "minimp3.h"

#define SAMPLE_RATE 44100
#define DECODER_MAX_SAMPLES 1152

// Reads up to len bytes at offset; returns how many were read.
typedef size_t (*read_fn)(void *context, uint32_t offset, uint8_t *to, size_t len);

typedef struct {
    read_fn read;
    void *context;
    uint32_t start, end; // where the audio is, without tags
    uint32_t next;       // offset of the next byte to read
    uint32_t bytes_per_second;
    size_t have;
    uint8_t buffer[4096];
    mp3dec_t mp3;
} decoder_t;

bool decoder_open(decoder_t *d, read_fn read, void *context, uint32_t size);
uint32_t decoder_duration_ms(const decoder_t *d);
void decoder_seek(decoder_t *d, uint32_t ms);
// Writes up to DECODER_MAX_SAMPLES mono samples. Returns 0 at the end.
// Needs about 17 KB of stack.
int decoder_next(decoder_t *d, int16_t *out);

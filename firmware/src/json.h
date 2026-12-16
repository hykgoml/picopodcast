// Reads JSON a piece at a time, so a file never has to fit in memory.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    JSON_ERROR, JSON_END, JSON_OBJECT, JSON_OBJECT_END, JSON_ARRAY, JSON_ARRAY_END,
    JSON_STRING, JSON_NUMBER, JSON_TRUE, JSON_FALSE, JSON_NULL
} json_kind_t;

typedef struct {
    int (*next)(void *context); // the next byte, or -1
    void *context;
    uint32_t at;    // bytes read so far
    uint32_t start; // where the last string or number began
    int held;       // a byte read too early, or -2
    char text[256]; // the last string in UTF-8, cut to fit between characters
    int64_t number; // the last number, without any fraction
} json_t;

void json_start(json_t *j, int (*next)(void *context), void *context);
json_kind_t json_next(json_t *j); // commas and colons are skipped
// Inside an object: puts the next key in text. False at the end or on an error, which
// shows up as JSON_ERROR in kind if that is not NULL.
bool json_key(json_t *j, json_kind_t *kind);
bool json_skip(json_t *j, json_kind_t kind); // the rest of a value that started with kind

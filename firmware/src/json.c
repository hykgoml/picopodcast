#include "json.h"
#include <stddef.h>
#include <string.h>

void json_start(json_t *j, int (*next)(void *context), void *context) {
    memset(j, 0, sizeof *j);
    j->next = next;
    j->context = context;
    j->held = -2;
}

static int take(json_t *j) {
    int c = j->held;
    j->held = -2;
    if (c == -2) {
        c = j->next(j->context);
        if (c >= 0) j->at++;
    }
    return c;
}

static int hex4(json_t *j) {
    int value = 0;
    for (int i = 0; i < 4; i++) {
        int c = take(j);
        int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                    : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0) return -1;
        value = value << 4 | digit;
    }
    return value;
}

static json_kind_t string(json_t *j) {
    size_t used = 0;
    bool full = false;
    int c;
    while ((c = take(j)) != '"') {
        uint8_t bytes[4] = {(uint8_t)c};
        size_t count = 1;
        if (c < 0x20) return JSON_ERROR; // includes the end of the file
        if (c == '\\') {
            c = take(j);
            static const char from[] = "\"\\/bfnrt", to[] = "\"\\/\b\f\n\r\t";
            const char *found = c > 0 ? strchr(from, c) : NULL;
            if (found) {
                bytes[0] = (uint8_t)to[found - from];
            } else if (c == 'u') {
                int32_t code = hex4(j);
                if (code < 0) return JSON_ERROR;
                if (code >= 0xD800 && code < 0xDC00) { // half of a pair
                    if (take(j) != '\\' || take(j) != 'u') return JSON_ERROR;
                    int32_t low = hex4(j);
                    if (low < 0xDC00 || low > 0xDFFF) return JSON_ERROR;
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }
                if (code == 0) code = '?';
                count = code < 0x80 ? 1 : code < 0x800 ? 2 : code < 0x10000 ? 3 : 4;
                for (size_t i = count - 1; i > 0; i--, code >>= 6) bytes[i] = (uint8_t)(0x80 | (code & 0x3F));
                bytes[0] = (uint8_t)(code | (count == 1 ? 0 : 0xF00 >> count));
            } else {
                return JSON_ERROR;
            }
        }
        if (full) continue;
        if (used + count >= sizeof j->text) { // drop a character that was only partly kept
            full = true;
            if (count == 1 && (bytes[0] & 0xC0) == 0x80) {
                while (used > 0 && ((uint8_t)j->text[used - 1] & 0xC0) == 0x80) used--;
                if (used > 0) used--;
            }
            continue;
        }
        memcpy(j->text + used, bytes, count);
        used += count;
    }
    j->text[used] = 0;
    return JSON_STRING;
}

static json_kind_t number(json_t *j, int c) {
    bool negative = c == '-', whole = true;
    int digits = 0;
    j->number = 0;
    if (negative) c = take(j);
    for (;; c = take(j)) {
        if (c >= '0' && c <= '9') {
            digits++;
            if (whole && j->number < INT64_MAX / 10 - 1) j->number = j->number * 10 + (c - '0');
        } else if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
            whole = false;
        } else {
            break;
        }
    }
    j->held = c;
    if (negative) j->number = -j->number;
    return digits ? JSON_NUMBER : JSON_ERROR;
}

static json_kind_t word(json_t *j, const char *rest, json_kind_t kind) {
    for (; *rest; rest++)
        if (take(j) != *rest) return JSON_ERROR;
    return kind;
}

json_kind_t json_next(json_t *j) {
    int c;
    do c = take(j);
    while (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == ',' || c == ':');
    j->start = j->at - 1;
    switch (c) {
    case -1: return JSON_END;
    case '{': return JSON_OBJECT;
    case '}': return JSON_OBJECT_END;
    case '[': return JSON_ARRAY;
    case ']': return JSON_ARRAY_END;
    case '"': return string(j);
    case 't': return word(j, "rue", JSON_TRUE);
    case 'f': return word(j, "alse", JSON_FALSE);
    case 'n': return word(j, "ull", JSON_NULL);
    default: return c == '-' || (c >= '0' && c <= '9') ? number(j, c) : JSON_ERROR;
    }
}

bool json_key(json_t *j, json_kind_t *kind) {
    json_kind_t got = json_next(j);
    if (got != JSON_STRING && got != JSON_OBJECT_END) got = JSON_ERROR;
    if (kind) *kind = got;
    return got == JSON_STRING;
}

bool json_skip(json_t *j, json_kind_t kind) {
    int depth = 0;
    for (;; kind = json_next(j)) {
        if (kind == JSON_ERROR || kind == JSON_END) return false;
        if (kind == JSON_OBJECT || kind == JSON_ARRAY) depth++;
        if (kind == JSON_OBJECT_END || kind == JSON_ARRAY_END) depth--;
        if (depth < 0) return false;
        if (depth == 0) return true;
    }
}

// Headphones: finding, pairing, connecting, and sending them sound.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BUTTON_PLAY,
    BUTTON_PAUSE,
    BUTTON_FORWARD,
    BUTTON_BACK,
} button_t;

typedef struct {
    void (*audio)(int16_t *mono, int samples); // asks for the next samples
    void (*button)(button_t button);           // pressed on the headphones
    void (*connected)(bool connected, bool newly_paired);
} headphones_callbacks_t;

void headphones_start(const headphones_callbacks_t *callbacks);
void headphones_sound(bool on); // whether there is sound to send

bool headphones_connected(void);
void headphones_find(void);
void headphones_pair(int number);    // from the last search, counting from 1
void headphones_connect(int number); // from the paired list; 0 means the last used
void headphones_disconnect(void);
void headphones_forget(int number);  // 0 means all
void headphones_print_paired(void);
void headphones_print_status(void);

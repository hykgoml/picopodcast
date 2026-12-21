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
    void (*volume)(int percent);               // changed on the headphones
} headphones_callbacks_t;

void headphones_start(const headphones_callbacks_t *callbacks);
void headphones_sound(bool on); // whether there is sound to send

void headphones_set_volume(int percent); // kept, and sent whenever headphones can take it
bool headphones_volume_works(void);      // the headphones apply it; if not, the player must

bool headphones_ready(void); // Bluetooth has started, so the rest can be used
bool headphones_connected(void);

typedef enum {
    HEADPHONES_OFF, HEADPHONES_SEARCHING, HEADPHONES_CONNECTING, HEADPHONES_PAIRING, HEADPHONES_CONNECTED
} headphones_state_t;
headphones_state_t headphones_state(void);
int headphones_paired_count(void);
const char *headphones_paired_name(int index); // these count from 0
bool headphones_paired_connected(int index);
bool headphones_paired_working(int index); // false if it must be paired again
int headphones_found_count(void);
const char *headphones_found_name(int index);
int headphones_found_signal(int index); // dBm

// These print what happens, and count from 1
void headphones_find(void);
void headphones_pair(int number);    // from the last search, counting from 1
void headphones_connect(int number); // from the paired list; 0 means the last used
void headphones_disconnect(void);
void headphones_forget(int number);  // 0 means all
void headphones_print_paired(void);
void headphones_print_status(void);

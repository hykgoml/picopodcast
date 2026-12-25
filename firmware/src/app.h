// Ties the sound, the earbuds and the screens together.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "headphones.h"
#include "ui.h"

extern const ui_host_t app_screens;
extern const headphones_callbacks_t app_headphones;

void app_init(void);
void app_tick(void); // call about every 20 ms
void app_play(bool on);
void app_skip(int32_t ms);
void app_start_over(void);
void app_set_volume(int percent);
bool app_toggle_repeat(void);
void app_open_book(int number);
void app_print_books(void);
void app_open(int number); // an episode, as app_print_episodes numbers them
void app_play_clip(void);  // the built-in test
void app_print_episodes(void);
void app_chime(void);
void app_stay_paused(void); // do not carry on by itself at the next connection
bool app_mac_start(bool read_only); // lets a computer use the card; false if it cannot
void app_mac_stop(void);
void app_print_status(void);
bool app_card_trouble(void); // the card is missing or cannot be read

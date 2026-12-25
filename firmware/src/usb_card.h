// Lets a computer use the card over USB. The computer's requests arrive on the main core
// and the card is used on the second one, with a queue between them so both can be busy.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define USB_CARD_SPACE 32768 // bytes needed for the queue

// To begin: usb_card_start, then run usb_card_serve on the second core. It returns once
// everything is stored after usb_card_stop, the computer's eject, or a failure.
void usb_card_start(uint8_t *space, bool read_only);
int usb_card_serve(void); // returns whether the card still works
void usb_card_stop(void);

bool usb_card_open(void);      // the computer may use the card
bool usb_card_read_only(void);
bool usb_card_used(void);      // the computer has looked at the card
bool usb_card_ejected(void);   // the last session was ended by the computer
uint32_t usb_card_sectors(void);
uint32_t usb_card_written_kb(void);

// The computer's requests, in whole sectors. They return how many bytes were dealt with,
// 0 to be asked again shortly, or -1 for failure.
int32_t usb_card_read(uint32_t sector, uint8_t *to, uint32_t size);
int32_t usb_card_write(uint32_t sector, const uint8_t *from, uint32_t size);
bool usb_card_stored(void); // nothing is waiting to be written
void usb_card_eject(void);

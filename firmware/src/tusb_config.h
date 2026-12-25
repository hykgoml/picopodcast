// What the player is over USB: a serial port for typed commands, and a drive for the card.
// Used instead of the Pico SDK's own file of this name.
#pragma once
#include "pico/stdio_usb.h"

#define CFG_TUSB_RHPORT0_MODE OPT_MODE_DEVICE
#define CFG_TUD_CDC 1
#define CFG_TUD_CDC_RX_BUFSIZE 64
#define CFG_TUD_CDC_TX_BUFSIZE 64
#define CFG_TUD_CDC_EP_BUFSIZE 64
#define CFG_TUD_MSC 1
#define CFG_TUD_MSC_EP_BUFSIZE 4096
#define CFG_TUD_VENDOR 0 // the reset interface has its own driver, in the SDK

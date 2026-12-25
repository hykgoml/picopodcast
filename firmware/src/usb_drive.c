// Shows the card to a computer as a USB drive. The drive is always there but, like a card
// reader, has nothing in it until usb_card.c opens the card. Everything here is called by
// TinyUSB on the main core.
#include <string.h>
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "pico/usb_reset.h"
#include "tusb.h"
#include "usb_card.h"

#define EJECT_WAIT_US 3000000

// What the player says it is. The first three interfaces are as the Pico SDK has them,
// so that picotool still finds the player.

enum { SERIAL, SERIAL_DATA, RESET, DRIVE, INTERFACES };
enum { TEXT_LANGUAGE, TEXT_MAKER, TEXT_PRODUCT, TEXT_NUMBER, TEXT_SERIAL, TEXT_RESET, TEXT_DRIVE, TEXTS };
static_assert(RESET == PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF, "the reset interface must be where the SDK expects it");

#define SIZE (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_RPI_RESET_DESC_LEN + TUD_MSC_DESC_LEN)

static const uint8_t configuration[SIZE] = {
    TUD_CONFIG_DESCRIPTOR(1, INTERFACES, 0, SIZE, 0, 250),
    TUD_CDC_DESCRIPTOR(SERIAL, TEXT_SERIAL, 0x81, 8, 0x02, 0x82, 64),
    TUD_RPI_RESET_DESCRIPTOR(RESET, TEXT_RESET),
    TUD_MSC_DESCRIPTOR(DRIVE, TEXT_DRIVE, 0x03, 0x83, 64),
};

static const tusb_desc_device_t device = {
    .bLength = sizeof device,
    .bDescriptorType = TUSB_DESC_DEVICE,
#if PICO_USB_RESET_SUPPORT_MS_OS_20_DESCRIPTOR
    .bcdUSB = 0x0210,
#else
    .bcdUSB = 0x0200,
#endif
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x2E8A, // Raspberry Pi
    .idProduct = 0x0009,
    .bcdDevice = 0x0101,
    .iManufacturer = TEXT_MAKER,
    .iProduct = TEXT_PRODUCT,
    .iSerialNumber = TEXT_NUMBER,
    .bNumConfigurations = 1,
};

const uint8_t *tud_descriptor_device_cb(void) { return (const uint8_t *)&device; }

const uint8_t *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return configuration;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t language) {
    static const char *const texts[TEXTS] = {"", "Raspberry Pi", "PicoPodcast", "", "PicoPodcast serial", "Reset", "PicoPodcast card"};
    static uint16_t reply[32];
    (void)language;
    if (index >= TEXTS) return NULL;
    char number[PICO_UNIQUE_BOARD_ID_SIZE_BYTES * 2 + 1];
    const char *text = texts[index];
    if (index == TEXT_NUMBER) {
        pico_get_unique_board_id_string(number, sizeof number);
        text = number;
    }
    size_t length = strlen(text);
    for (size_t i = 0; i < length; i++) reply[1 + i] = (uint8_t)text[i];
    if (index == TEXT_LANGUAGE) reply[1] = 0x0409, length = 1; // English
    reply[0] = (uint16_t)(TUSB_DESC_STRING << 8 | (2 * length + 2));
    return reply;
}

// The drive

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor[8], uint8_t product[16], uint8_t revision[4]) {
    (void)lun;
    memcpy(vendor, "Pico    ", 8);
    memcpy(product, "PicoPodcast     ", 16);
    memcpy(revision, "1.0 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun) {
    if (usb_card_open()) return true;
    tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0); // nothing in it
    return false;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *count, uint16_t *size) {
    (void)lun;
    *count = usb_card_sectors();
    *size = 512;
}

bool tud_msc_is_writable_cb(uint8_t lun) {
    (void)lun;
    return !usb_card_read_only();
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t sector, uint32_t offset, void *to, uint32_t size) {
    (void)lun;
    return offset ? -1 : usb_card_read(sector, to, size);
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t sector, uint32_t offset, uint8_t *from, uint32_t size) {
    (void)lun;
    return offset ? -1 : usb_card_write(sector, from, size);
}

static bool wait_until_stored(void) {
    uint32_t began = time_us_32();
    while (!usb_card_stored())
        if (time_us_32() - began > EJECT_WAIT_US) return false;
    return usb_card_open();
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power, bool start, bool load_eject) {
    (void)lun;
    (void)power;
    if (start || !usb_card_open()) return true;
    if (!wait_until_stored()) return false;
    if (load_eject) usb_card_eject();
    return true;
}

int32_t tud_msc_scsi_cb(uint8_t lun, const uint8_t command[16], void *buffer, uint16_t size) {
    (void)buffer;
    (void)size;
    if (command[0] == 0x35) { // finish writing
        if (wait_until_stored()) return 0;
        tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0C, 0);
        return -1;
    }
    tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0);
    return -1;
}

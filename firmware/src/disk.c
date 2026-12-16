// Connects the FAT library to the card.
#include "ff.h"
#include "diskio.h"
#include "sd.h"

// The library calls this by itself after a failure. It must not start the card, which may
// be a different one by now; only card_load does that.
DSTATUS disk_initialize(BYTE drive) { return disk_status(drive); }

DSTATUS disk_status(BYTE drive) {
    (void)drive;
    return sd_ready() ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE drive, BYTE *to, LBA_t sector, UINT count) {
    (void)drive;
    return sd_read(sector, to, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE drive, const BYTE *from, LBA_t sector, UINT count) {
    (void)drive;
    return sd_write(sector, from, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE drive, BYTE what, void *buffer) {
    (void)drive;
    (void)buffer;
    if (what != CTRL_SYNC) return RES_PARERR;
    return sd_flush() ? RES_OK : RES_ERROR;
}

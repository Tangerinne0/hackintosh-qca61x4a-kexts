#pragma once

#include <stdint.h>
#include <stddef.h>

struct QCAFirmwareBlob {
    const char    *name;      // e.g. "rampatch_usb_00000302.bin" or "nvm_usb_00000302.bin"
    const uint8_t *data;
    size_t         size;
};

// Looks up an embedded QCA Bluetooth firmware file by basename (case-insensitive).
const QCAFirmwareBlob *findQCAFirmware(const char *basename);

// Returns total number of embedded firmware files in the kext binary.
size_t getQCAFirmwareCount();

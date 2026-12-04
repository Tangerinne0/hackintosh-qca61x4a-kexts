#include "QCAFirmwareStore.hpp"
#include <string.h>

// NOTE:
// During normal builds (`make kext` or GitHub Actions), `scripts/embed_qca_firmware.py`
// overwrites/generates `GeneratedFirmwareData.inc` with official linux-firmware binaries
// (`rampatch_usb_00000302.bin`, `nvm_usb_00000302.bin`, etc.).

#if __has_include("GeneratedFirmwareData.inc")
#include "GeneratedFirmwareData.inc"
#else
#ifndef QCA_ALLOW_EMPTY_FW_FOR_SYNTAX_CHECK
#error "Missing GeneratedFirmwareData.inc! Run `python3 scripts/embed_qca_firmware.py` before compiling QCABluetoothFirmware.kext."
#endif
static const QCAFirmwareBlob kEmbeddedQCAFirmware[] = {};
#endif

static constexpr size_t kEmbeddedQCAFirmwareCount =
    sizeof(kEmbeddedQCAFirmware) / sizeof(kEmbeddedQCAFirmware[0]);

static bool asciiEqualIgnoreCase(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? static_cast<char>(*a + ('a' - 'A')) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? static_cast<char>(*b + ('a' - 'A')) : *b;
        if (ca != cb) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

const QCAFirmwareBlob *findQCAFirmware(const char *basename) {
    if (!basename) {
        return nullptr;
    }
    for (size_t i = 0; i < kEmbeddedQCAFirmwareCount; ++i) {
        if (asciiEqualIgnoreCase(kEmbeddedQCAFirmware[i].name, basename)) {
            return &kEmbeddedQCAFirmware[i];
        }
    }
    return nullptr;
}

size_t getQCAFirmwareCount() {
    return kEmbeddedQCAFirmwareCount;
}

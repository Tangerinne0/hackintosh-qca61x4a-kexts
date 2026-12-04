#pragma once

#include <stdint.h>
#include <stddef.h>
#include <libkern/OSByteOrder.h>

// Vendor-specific USB DFU / HCI control requests (from Linux drivers/bluetooth/btusb.c)
#define QCA_DFU_DOWNLOAD            0x01
#define QCA_CHECK_STATUS            0x05
#define QCA_GET_TARGET_VERSION      0x09

// Status bitmask returned by QCA_CHECK_STATUS
#define QCA_SYSCFG_UPDATED          0x40
#define QCA_PATCH_UPDATED           0x80
#define QCA_FW_FULLY_UPDATED        (QCA_PATCH_UPDATED | QCA_SYSCFG_UPDATED)

// Multi-NVM board-id flag in QCAVersion::flag upper byte
#define QCA_FLAG_MULTI_NVM          0x80

// Transfer geometry & timeouts
#define QCA_DFU_PACKET_LEN          4096
#define QCA_DFU_CTRL_TIMEOUT_MS     3000
#define QCA_DFU_BULK_TIMEOUT_MS     3000
#define QCA_EP2_SWITCH_DELAY_MS     20
#define QCA_BT_RESET_WAIT_MS        100
#define QCA_DEFAULT_BULK_OUT_EP     0x02

// Special WCN6855 GlobalFoundries ROM versions
#define WCN6855_2_0_RAM_VERSION_GF  0x00120100
#define WCN6855_2_1_RAM_VERSION_GF  0x00120200

#pragma pack(push, 1)

struct QCAVersion {
    uint32_t rom_version;
    uint32_t patch_version;
    uint32_t ram_version;
    uint8_t  chip_id;
    uint8_t  platform_id;
    uint16_t flag;
    uint8_t  reserved[4];
};

struct QCARampatchVersion {
    uint16_t rom_version_high;
    uint16_t rom_version_low;
    uint16_t patch_version;
};

#pragma pack(pop)

static_assert(sizeof(QCAVersion) == 20, "QCAVersion must be 20 bytes packed");
static_assert(sizeof(QCARampatchVersion) == 6, "QCARampatchVersion must be 6 bytes packed");

struct QCADeviceInfo {
    uint32_t rom_version;
    uint8_t  rampatch_hdr;
    uint8_t  nvm_hdr;
    uint8_t  ver_offset;
    const char *chip_name;
};

static const QCADeviceInfo kQCADevicesTable[] = {
    { 0x00000100, 20, 4,  8, "QCA Rome 1.0" },
    { 0x00000101, 20, 4,  8, "QCA Rome 1.1" },
    { 0x00000200, 28, 4, 16, "QCA Rome 2.0" },
    { 0x00000201, 28, 4, 16, "QCA Rome 2.1" },
    { 0x00000300, 28, 4, 16, "QCA Rome 3.0" },
    { 0x00000302, 28, 4, 16, "QCA Rome 3.2 (QCA61x4A / QCA6174A)" },
    { 0x00130100, 40, 4, 16, "Qualcomm WCN6855 2.0" },
    { 0x00130200, 40, 4, 16, "Qualcomm WCN6855 2.1" },
    { 0x00130201, 40, 4, 16, "Qualcomm WCN6855 2.1.1" },
    { 0x00140100, 40, 4, 16, "Qualcomm WCN6750 1.0" },
    { 0x00410000, 40, 4, 16, "Qualcomm WCN7850 2.0" },
};

static constexpr size_t kQCADevicesTableCount = sizeof(kQCADevicesTable) / sizeof(kQCADevicesTable[0]);

inline uint16_t qcaExtractBoardId(const QCAVersion &ver) {
    uint16_t flag = OSSwapLittleToHostInt16(ver.flag);
    uint16_t boardId = 0;
    if (((flag >> 8) & 0xFF) == QCA_FLAG_MULTI_NVM) {
        // Upper byte: platform_id, lower byte: chip_id (matches Linux btusb.c)
        boardId = (static_cast<uint16_t>(ver.platform_id) << 8) | static_cast<uint16_t>(ver.chip_id);
    }
    return boardId;
}

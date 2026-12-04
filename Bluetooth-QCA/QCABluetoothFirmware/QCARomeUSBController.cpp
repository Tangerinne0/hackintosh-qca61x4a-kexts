#include "QCARomeUSBController.hpp"
#include "QCAFirmwareStore.hpp"
#include "QCALog.hpp"

#include <IOKit/usb/IOUSBHostFamily.h>
#include <libkern/libkern.h>
#include <libkern/OSByteOrder.h>
#include <string.h>

QCARomeUSBController::QCARomeUSBController(IOService *client, IOUSBHostDevice *device, bool forceReload)
    : m_pClient(client),
      m_pDevice(device),
      m_pInterface(nullptr),
      m_pBulkOutPipe(nullptr),
      m_bConfigValue(1),
      m_configuredByDriver(false),
      m_forceReload(forceReload) {}

QCARomeUSBController::~QCARomeUSBController() {
    OSSafeReleaseNULL(m_pBulkOutPipe);
    if (m_pInterface) {
        if (m_pClient && m_pInterface->isOpen(m_pClient)) {
            m_pInterface->close(m_pClient);
        }
        OSSafeReleaseNULL(m_pInterface);
    }
}

IOUSBHostInterface *QCARomeUSBController::findInterfaceZero() {
    if (!m_pDevice) {
        return nullptr;
    }

    OSIterator *iter = m_pDevice->getChildIterator(gIOServicePlane);
    if (!iter) {
        return nullptr;
    }

    IOUSBHostInterface *matched = nullptr;
    while (OSObject *obj = iter->getNextObject()) {
        IOUSBHostInterface *iface = OSDynamicCast(IOUSBHostInterface, obj);
        if (!iface) {
            continue;
        }
        const StandardUSB::InterfaceDescriptor *desc = iface->getInterfaceDescriptor();
        if (!desc) {
            continue;
        }
        QCADbg("Inspecting USB interface bInterfaceNumber=%u class=0x%02x sub=0x%02x proto=0x%02x",
               desc->bInterfaceNumber,
               desc->bInterfaceClass,
               desc->bInterfaceSubClass,
               desc->bInterfaceProtocol);

        if (desc->bInterfaceNumber == 0) {
            iface->retain();
            matched = iface;
            break;
        }
    }

    iter->release();
    return matched;
}

bool QCARomeUSBController::prepareUSBInterfaceAndBulkPipe() {
    const StandardUSB::ConfigurationDescriptor *confDesc = m_pDevice->getConfigurationDescriptor(0);
    if (!confDesc) {
        QCALog("Failed to read USB configuration descriptor 0");
        return false;
    }
    m_bConfigValue = confDesc->bConfigurationValue;

    m_pInterface = findInterfaceZero();
    if (!m_pInterface) {
        QCADbg("Device has no active interfaces yet; setting configuration=%u (matchInterfaces=false) for DFU",
               m_bConfigValue);
        IOReturn cfgRet = m_pDevice->setConfiguration(m_bConfigValue, false);
        if (cfgRet != kIOReturnSuccess) {
            QCALog("setConfiguration(%u, false) failed: 0x%08x", m_bConfigValue, cfgRet);
            return false;
        }
        m_configuredByDriver = true;
        IOSleep(10);
        m_pInterface = findInterfaceZero();
    }

    if (!m_pInterface) {
        QCALog("Could not locate USB interface 0 on QCA Bluetooth controller");
        return false;
    }

    if (!m_pInterface->open(m_pClient)) {
        QCALog("Failed to open IOUSBHostInterface 0 exclusively");
        OSSafeReleaseNULL(m_pInterface);
        return false;
    }

    const StandardUSB::ConfigurationDescriptor *ifaceConfDesc = m_pInterface->getConfigurationDescriptor();
    const StandardUSB::InterfaceDescriptor *ifaceDesc = m_pInterface->getInterfaceDescriptor();

    uint8_t bulkOutAddr = QCA_DEFAULT_BULK_OUT_EP;
    if (ifaceConfDesc && ifaceDesc) {
        const StandardUSB::EndpointDescriptor *epDesc = nullptr;
        while ((epDesc = StandardUSB::getNextEndpointDescriptor(ifaceConfDesc, ifaceDesc, epDesc)) != nullptr) {
            uint8_t epType = StandardUSB::getEndpointType(epDesc);
            uint8_t epDir = StandardUSB::getEndpointDirection(epDesc);
            QCADbg("Endpoint addr=0x%02x type=%u dir=%u maxPacket=%u",
                   epDesc->bEndpointAddress, epType, epDir,
                   OSSwapLittleToHostInt16(epDesc->wMaxPacketSize));
            if (epType == kEndpointTypeBulk && epDir == kEndpointDirectionOut) {
                bulkOutAddr = epDesc->bEndpointAddress;
                break;
            }
        }
    }

    m_pBulkOutPipe = m_pInterface->copyPipe(bulkOutAddr);
    if (!m_pBulkOutPipe) {
        QCALog("Failed to copy Bulk-OUT pipe at endpoint 0x%02x", bulkOutAddr);
        m_pInterface->close(m_pClient);
        OSSafeReleaseNULL(m_pInterface);
        return false;
    }

    QCADbg("Opened interface 0 and Bulk-OUT pipe 0x%02x successfully", bulkOutAddr);
    return true;
}

IOReturn QCARomeUSBController::sendVendorRequestIn(uint8_t bRequest, void *data, uint16_t wLength, uint32_t &bytesTransferred) {
    StandardUSB::DeviceRequest req = {};
    req.bmRequestType = makeDeviceRequestbmRequestType(
        kRequestDirectionIn,
        kRequestTypeVendor,
        kRequestRecipientDevice
    );
    req.bRequest = bRequest;
    req.wValue = 0;
    req.wIndex = 0;
    req.wLength = wLength;

    bytesTransferred = 0;
    return m_pDevice->deviceRequest(m_pClient, req, data, bytesTransferred, QCA_DFU_CTRL_TIMEOUT_MS);
}

IOReturn QCARomeUSBController::sendVendorRequestOut(uint8_t bRequest, void *data, uint16_t wLength, uint32_t &bytesTransferred) {
    StandardUSB::DeviceRequest req = {};
    req.bmRequestType = makeDeviceRequestbmRequestType(
        kRequestDirectionOut,
        kRequestTypeVendor,
        kRequestRecipientDevice
    );
    req.bRequest = bRequest;
    req.wValue = 0;
    req.wIndex = 0;
    req.wLength = wLength;

    bytesTransferred = 0;
    return m_pDevice->deviceRequest(m_pClient, req, data, bytesTransferred, QCA_DFU_CTRL_TIMEOUT_MS);
}

bool QCARomeUSBController::getTargetVersion(QCAVersion &outVer) {
    memset(&outVer, 0, sizeof(outVer));
    uint32_t bytesRead = 0;

    // Allocate DMA-safe heap buffer for EP0 IN transfer
    void *tmpBuf = IOMalloc(sizeof(QCAVersion));
    if (!tmpBuf) {
        return false;
    }
    memset(tmpBuf, 0, sizeof(QCAVersion));

    IOReturn ret = sendVendorRequestIn(QCA_GET_TARGET_VERSION, tmpBuf, sizeof(QCAVersion), bytesRead);
    if (ret != kIOReturnSuccess || bytesRead < 12) {
        QCALog("QCA_GET_TARGET_VERSION (0x09) failed: ret=0x%08x bytes=%u", ret, bytesRead);
        IOFree(tmpBuf, sizeof(QCAVersion));
        return false;
    }

    memcpy(&outVer, tmpBuf, (bytesRead <= sizeof(QCAVersion)) ? bytesRead : sizeof(QCAVersion));
    IOFree(tmpBuf, sizeof(QCAVersion));
    return true;
}

bool QCARomeUSBController::checkStatus(uint8_t &outStatus) {
    outStatus = 0;
    uint32_t bytesRead = 0;
    uint8_t *tmpBuf = static_cast<uint8_t *>(IOMalloc(4));
    if (!tmpBuf) {
        return false;
    }
    memset(tmpBuf, 0, 4);

    IOReturn ret = sendVendorRequestIn(QCA_CHECK_STATUS, tmpBuf, sizeof(uint8_t), bytesRead);
    if (ret != kIOReturnSuccess || bytesRead < 1) {
        QCALog("QCA_CHECK_STATUS (0x05) failed: ret=0x%08x bytes=%u", ret, bytesRead);
        IOFree(tmpBuf, 4);
        return false;
    }

    outStatus = tmpBuf[0];
    IOFree(tmpBuf, 4);
    return true;
}

const QCADeviceInfo *QCARomeUSBController::lookupDeviceInfo(uint32_t romVersion) const {
    for (size_t i = 0; i < kQCADevicesTableCount; ++i) {
        if (kQCADevicesTable[i].rom_version == romVersion) {
            return &kQCADevicesTable[i];
        }
    }
    return nullptr;
}

void QCARomeUSBController::buildNvmFilename(char *buf, size_t bufSize, const QCAVersion &ver, bool withBoardId) const {
    uint32_t romVer = OSSwapLittleToHostInt32(ver.rom_version);
    uint16_t boardId = qcaExtractBoardId(ver);

    if (withBoardId && boardId != 0) {
        snprintf(buf, bufSize, "nvm_usb_%08x_%04x.bin", romVer, boardId);
        return;
    }

    if (romVer == WCN6855_2_0_RAM_VERSION_GF || romVer == WCN6855_2_1_RAM_VERSION_GF) {
        snprintf(buf, bufSize, "nvm_usb_%08x_gf.bin", romVer);
    } else {
        snprintf(buf, bufSize, "nvm_usb_%08x.bin", romVer);
    }
}

bool QCARomeUSBController::downloadFirmware(const uint8_t *fwData, size_t fwSize, size_t hdrSize, const char *label) {
    if (!fwData || fwSize == 0 || !m_pBulkOutPipe) {
        return false;
    }

    size_t remaining = fwSize;
    size_t sent = 0;
    size_t ctrlLen = (remaining < hdrSize) ? remaining : hdrSize;

    void *hdrBuf = IOMalloc(ctrlLen);
    if (!hdrBuf) {
        QCALog("[%s] Failed to allocate %zu-byte control header buffer", label, ctrlLen);
        return false;
    }
    memcpy(hdrBuf, fwData, ctrlLen);

    uint32_t ctrlSent = 0;
    IOReturn ret = sendVendorRequestOut(QCA_DFU_DOWNLOAD, hdrBuf, static_cast<uint16_t>(ctrlLen), ctrlSent);
    IOFree(hdrBuf, ctrlLen);

    if (ret != kIOReturnSuccess || ctrlSent != ctrlLen) {
        QCALog("[%s] Failed to send %zu-byte DFU header via EP0: ret=0x%08x sent=%u",
               label, ctrlLen, ret, ctrlSent);
        return false;
    }

    sent += ctrlLen;
    remaining -= ctrlLen;

    // Endpoint 2 requires ~20ms to switch from ACL mode to DFU mode (per Linux btusb.c)
    IOSleep(QCA_EP2_SWITCH_DELAY_MS);

    if (remaining == 0) {
        return true;
    }

    IOBufferMemoryDescriptor *bulkMem = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task,
        kIODirectionOut,
        QCA_DFU_PACKET_LEN
    );
    if (!bulkMem) {
        QCALog("[%s] Failed to allocate IOBufferMemoryDescriptor (%u bytes)", label, QCA_DFU_PACKET_LEN);
        return false;
    }

    bool ok = true;
    while (remaining > 0) {
        size_t chunkSize = (remaining < QCA_DFU_PACKET_LEN) ? remaining : QCA_DFU_PACKET_LEN;
        memcpy(bulkMem->getBytesNoCopy(), fwData + sent, chunkSize);
        bulkMem->setLength(chunkSize);

        uint32_t bulkSent = 0;
        ret = m_pBulkOutPipe->io(bulkMem, static_cast<uint32_t>(chunkSize), bulkSent, QCA_DFU_BULK_TIMEOUT_MS);
        if (ret != kIOReturnSuccess || bulkSent != chunkSize) {
            QCALog("[%s] Bulk DFU transfer failed at offset %zu/%zu: ret=0x%08x sent=%u expected=%zu",
                   label, sent, fwSize, ret, bulkSent, chunkSize);
            ok = false;
            break;
        }

        sent += chunkSize;
        remaining -= chunkSize;
    }

    OSSafeReleaseNULL(bulkMem);
    if (ok) {
        QCALog("[%s] Uploaded %zu bytes successfully (hdr=%zu, bulk=%zu)",
               label, fwSize, ctrlLen, fwSize - ctrlLen);
    }
    return ok;
}

bool QCARomeUSBController::loadRampatch(const QCAVersion &ver, const QCADeviceInfo &info, char *usedName, size_t usedNameSize) {
    uint32_t verRom = OSSwapLittleToHostInt32(ver.rom_version);
    uint32_t verPatch = OSSwapLittleToHostInt32(ver.patch_version);

    char fwName[64] = {};
    snprintf(fwName, sizeof(fwName), "rampatch_usb_%08x.bin", verRom);

    const QCAFirmwareBlob *blob = findQCAFirmware(fwName);
    if (!blob) {
        QCALog("Embedded rampatch firmware '%s' not found (embedded count=%zu)", fwName, getQCAFirmwareCount());
        return false;
    }

    if (blob->size < info.rampatch_hdr || blob->size < static_cast<size_t>(info.ver_offset) + sizeof(QCARampatchVersion)) {
        QCALog("Rampatch '%s' size (%zu) is smaller than header/ver_offset (%u)", fwName, blob->size, info.rampatch_hdr);
        return false;
    }

    const auto *rver = reinterpret_cast<const QCARampatchVersion *>(blob->data + info.ver_offset);
    uint16_t rverRomLow = OSSwapLittleToHostInt16(rver->rom_version_low);
    uint16_t rverPatch = OSSwapLittleToHostInt16(rver->patch_version);

    uint32_t rverRom = 0;
    if ((verRom & ~0xFFFFU) != 0) {
        uint16_t rverRomHigh = OSSwapLittleToHostInt16(rver->rom_version_high);
        rverRom = (static_cast<uint32_t>(rverRomHigh) << 16) | static_cast<uint32_t>(rverRomLow);
    } else {
        rverRom = rverRomLow;
    }

    QCALog("Rampatch '%s' (%zu bytes): file_rom=0x%08x file_patch=0x%04x | chip_rom=0x%08x chip_patch=0x%04x",
           fwName, blob->size, rverRom, rverPatch, verRom, verPatch);

    if (rverRom != verRom) {
        QCALog("Rampatch ROM version mismatch (file 0x%08x != chip 0x%08x)", rverRom, verRom);
        return false;
    }

    if (rverPatch <= verPatch && !m_forceReload) {
        QCALog("Controller already runs equal/newer patch (0x%04x >= 0x%04x); skipping rampatch upload",
               verPatch, rverPatch);
        snprintf(usedName, usedNameSize, "%s(cached)", fwName);
        return true;
    }

    if (!downloadFirmware(blob->data, blob->size, info.rampatch_hdr, fwName)) {
        return false;
    }

    snprintf(usedName, usedNameSize, "%s", fwName);
    return true;
}

bool QCARomeUSBController::loadNvm(const QCAVersion &ver, const QCADeviceInfo &info, char *usedName, size_t usedNameSize) {
    char fwName[64] = {};
    buildNvmFilename(fwName, sizeof(fwName), ver, true);

    const QCAFirmwareBlob *blob = findQCAFirmware(fwName);
    if (!blob) {
        char fallbackName[64] = {};
        buildNvmFilename(fallbackName, sizeof(fallbackName), ver, false);
        if (strcmp(fwName, fallbackName) != 0) {
            QCADbg("Board-specific NVM '%s' not bundled; falling back to generic '%s'", fwName, fallbackName);
            snprintf(fwName, sizeof(fwName), "%s", fallbackName);
            blob = findQCAFirmware(fwName);
        }
    }

    if (!blob) {
        QCALog("Embedded NVM configuration '%s' not found", fwName);
        return false;
    }

    if (blob->size < info.nvm_hdr) {
        QCALog("NVM '%s' size (%zu) is invalid (< %u)", fwName, blob->size, info.nvm_hdr);
        return false;
    }

    if (!downloadFirmware(blob->data, blob->size, info.nvm_hdr, fwName)) {
        return false;
    }

    snprintf(usedName, usedNameSize, "%s", fwName);
    return true;
}

bool QCARomeUSBController::setup(char *outSummary, size_t outSummarySize) {
    QCAVersion ver = {};
    if (!getTargetVersion(ver)) {
        return false;
    }

    uint32_t verRom = OSSwapLittleToHostInt32(ver.rom_version);
    uint32_t verPatch = OSSwapLittleToHostInt32(ver.patch_version);
    uint32_t verRam = OSSwapLittleToHostInt32(ver.ram_version);

    const QCADeviceInfo *info = lookupDeviceInfo(verRom);
    if (!info) {
        if ((verRom & ~0xFFFFU) != 0) {
            QCALog("QCA controller rom=0x%08x does not require Rome rampatch/NVM", verRom);
            snprintf(outSummary, outSummarySize, "native_rom_0x%08x", verRom);
            return true;
        }
        QCALog("Unsupported QCA Rome ROM version: 0x%08x", verRom);
        return false;
    }

    uint8_t status = 0;
    if (!checkStatus(status)) {
        return false;
    }

    QCALog("Detected %s | rom=0x%08x patch=0x%04x ram=0x%08x status=0x%02x",
           info->chip_name, verRom, verPatch, verRam, status);

    if ((status & QCA_FW_FULLY_UPDATED) == QCA_FW_FULLY_UPDATED && !m_forceReload) {
        QCALog("Firmware already active on chip (status=0x%02x); skipping DFU transfer", status);
        snprintf(outSummary, outSummarySize, "cached:rom=0x%08x,patch=0x%04x", verRom, verPatch);
        return true;
    }

    if (!prepareUSBInterfaceAndBulkPipe()) {
        return false;
    }

    char rampatchName[64] = "none";
    char nvmName[64] = "none";

    if (!(status & QCA_PATCH_UPDATED) || m_forceReload) {
        if (!loadRampatch(ver, *info, rampatchName, sizeof(rampatchName))) {
            return false;
        }
    } else {
        snprintf(rampatchName, sizeof(rampatchName), "already_patched");
    }

    if (!(status & QCA_SYSCFG_UPDATED) || m_forceReload) {
        if (!loadNvm(ver, *info, nvmName, sizeof(nvmName))) {
            return false;
        }
        if (info->rom_version >= 0x00130201) {
            IOSleep(QCA_BT_RESET_WAIT_MS);
        } else {
            IOSleep(30);
        }
    } else {
        snprintf(nvmName, sizeof(nvmName), "already_configured");
    }

    // Verify post-upload status
    uint8_t postStatus = 0;
    QCAVersion postVer = {};
    if (checkStatus(postStatus) && getTargetVersion(postVer)) {
        QCALog("Firmware active! Post-DFU status=0x%02x patch=0x%04x (%s + %s)",
               postStatus,
               OSSwapLittleToHostInt32(postVer.patch_version),
               rampatchName,
               nvmName);
    }

    snprintf(outSummary, outSummarySize, "%s+%s", rampatchName, nvmName);
    return true;
}

void QCARomeUSBController::releaseHandlesAndPublishInterfaces() {
    OSSafeReleaseNULL(m_pBulkOutPipe);

    if (m_pInterface) {
        if (m_pClient && m_pInterface->isOpen(m_pClient)) {
            m_pInterface->close(m_pClient);
        }
        OSSafeReleaseNULL(m_pInterface);
    }

    if (!m_pDevice) {
        return;
    }

    if (m_configuredByDriver) {
        // Now that DFU on EP2 is finished, enable full interface matching for macOS Bluetooth stack
        QCADbg("Publishing USB interfaces via setConfiguration(%u, true)", m_bConfigValue);
        IOReturn ret = m_pDevice->setConfiguration(m_bConfigValue, true);
        if (ret != kIOReturnSuccess) {
            QCADbg("setConfiguration(%u, true) returned 0x%08x; registering child interfaces directly",
                   m_bConfigValue, ret);
            OSIterator *iter = m_pDevice->getChildIterator(gIOServicePlane);
            if (iter) {
                while (OSObject *obj = iter->getNextObject()) {
                    if (IOUSBHostInterface *iface = OSDynamicCast(IOUSBHostInterface, obj)) {
                        iface->registerService();
                    }
                }
                iter->release();
            }
        }
    }
}

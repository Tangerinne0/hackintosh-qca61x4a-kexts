#pragma once

#include <IOKit/IOService.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/usb/StandardUSB.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <IOKit/usb/IOUSBHostInterface.h>
#include <IOKit/usb/IOUSBHostPipe.h>

#include "QCAProtocol.hpp"

class QCARomeUSBController {
public:
    QCARomeUSBController(IOService *client, IOUSBHostDevice *device, bool forceReload);
    ~QCARomeUSBController();

    // Executes full QCA Rome / WCN USB DFU setup sequence (rampatch + NVM)
    bool setup(char *outSummary, size_t outSummarySize);

    // Releases DFU interface/pipe handles and ensures USB interfaces are registered for macOS bluetoothd
    void releaseHandlesAndPublishInterfaces();

private:
    bool prepareUSBInterfaceAndBulkPipe();
    IOUSBHostInterface *findInterfaceZero();

    IOReturn sendVendorRequestIn(uint8_t bRequest, void *data, uint16_t wLength, uint32_t &bytesTransferred);
    IOReturn sendVendorRequestOut(uint8_t bRequest, void *data, uint16_t wLength, uint32_t &bytesTransferred);

    bool getTargetVersion(QCAVersion &outVer);
    bool checkStatus(uint8_t &outStatus);

    const QCADeviceInfo *lookupDeviceInfo(uint32_t romVersion) const;
    void buildNvmFilename(char *buf, size_t bufSize, const QCAVersion &ver, bool withBoardId) const;

    bool loadRampatch(const QCAVersion &ver, const QCADeviceInfo &info, char *usedName, size_t usedNameSize);
    bool loadNvm(const QCAVersion &ver, const QCADeviceInfo &info, char *usedName, size_t usedNameSize);
    bool downloadFirmware(const uint8_t *fwData, size_t fwSize, size_t hdrSize, const char *label);

private:
    IOService          *m_pClient;
    IOUSBHostDevice    *m_pDevice;
    IOUSBHostInterface *m_pInterface;
    IOUSBHostPipe      *m_pBulkOutPipe;
    uint8_t             m_bConfigValue;
    bool                m_configuredByDriver;
    bool                m_forceReload;
};

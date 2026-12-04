#pragma once

#include <IOKit/IOService.h>
#include <IOKit/usb/IOUSBHostDevice.h>

// Namespace-safe class name for XNU kernel symbol table
#define QCABluetoothFirmware com_hackintosh_QCABluetoothFirmware

class QCABluetoothFirmware : public IOService {
    OSDeclareDefaultStructors(com_hackintosh_QCABluetoothFirmware)

public:
    bool init(OSDictionary *dictionary = nullptr) override;
    void free() override;

    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;

private:
    void cleanUpDeviceSession();
    void publishNativeControllerProperties(bool loaded, const char *fwSummary, uint16_t vid, uint16_t pid);

private:
    IOUSBHostDevice *m_pDevice { nullptr };
    bool             m_forceReload { false };
};

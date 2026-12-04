#include "QCABluetoothFirmware.hpp"
#include "QCARomeUSBController.hpp"
#include "QCALog.hpp"

#include <libkern/OSByteOrder.h>
#include <libkern/version.h>
#include <pexpert/pexpert.h>

bool gQCABTDebugLogging = false;

#define super IOService
OSDefineMetaClassAndStructors(com_hackintosh_QCABluetoothFirmware, IOService)

bool QCABluetoothFirmware::init(OSDictionary *dictionary) {
    if (!super::init(dictionary)) {
        return false;
    }

    int dummy = 0;
#ifdef DEBUG
    gQCABTDebugLogging = true;
#endif
    if (PE_parse_boot_argn("-qcabtdbg", &dummy, sizeof(dummy))) {
        gQCABTDebugLogging = true;
    }
    if (PE_parse_boot_argn("-qcabtforce", &dummy, sizeof(dummy))) {
        m_forceReload = true;
    }
    return true;
}

void QCABluetoothFirmware::free() {
    cleanUpDeviceSession();
    super::free();
}

IOService *QCABluetoothFirmware::probe(IOService *provider, SInt32 *score) {
    int disableArg = 0;
    if (PE_parse_boot_argn("-qcabtoff", &disableArg, sizeof(disableArg))) {
        QCALog("Disabled via -qcabtoff boot argument");
        return nullptr;
    }

    if (!super::probe(provider, score)) {
        return nullptr;
    }

    IOUSBHostDevice *usbDev = OSDynamicCast(IOUSBHostDevice, provider);
    if (!usbDev) {
        return nullptr;
    }

    // Do not re-claim a device that has already been initialized in this USB enumeration cycle.
    // Returning nullptr here allows BlueToolFixup / AppleUSBHostUserClient (bluetoothd) to claim it cleanly.
    OSBoolean *alreadyLoaded = OSDynamicCast(OSBoolean, usbDev->getProperty("FirmwareLoaded"));
    if (alreadyLoaded == kOSBooleanTrue && !m_forceReload) {
        QCADbg("Skipping probe: FirmwareLoaded is already true on provider");
        return nullptr;
    }

    const StandardUSB::DeviceDescriptor *devDesc = usbDev->getDeviceDescriptor();
    if (!devDesc) {
        return nullptr;
    }

    uint16_t vid = OSSwapLittleToHostInt16(devDesc->idVendor);
    uint16_t pid = OSSwapLittleToHostInt16(devDesc->idProduct);
    QCALog("Probing QCA USB Bluetooth controller VID=0x%04x PID=0x%04x (XNU Darwin %d)",
           vid, pid, version_major);

    return this;
}

bool QCABluetoothFirmware::start(IOService *provider) {
    if (!super::start(provider)) {
        return false;
    }

    m_pDevice = OSDynamicCast(IOUSBHostDevice, provider);
    if (!m_pDevice) {
        return false;
    }
    m_pDevice->retain();

    const StandardUSB::DeviceDescriptor *devDesc = m_pDevice->getDeviceDescriptor();
    uint16_t vid = devDesc ? OSSwapLittleToHostInt16(devDesc->idVendor) : 0;
    uint16_t pid = devDesc ? OSSwapLittleToHostInt16(devDesc->idProduct) : 0;

    if (!m_pDevice->open(this)) {
        QCALog("Failed to open IOUSBHostDevice (VID=0x%04x PID=0x%04x) exclusively", vid, pid);
        cleanUpDeviceSession();
        return false;
    }

    char fwSummary[160] = {};
    bool ok = false;
    {
        QCARomeUSBController controller(this, m_pDevice, m_forceReload);
        ok = controller.setup(fwSummary, sizeof(fwSummary));
        controller.releaseHandlesAndPublishInterfaces();
    }

    publishNativeControllerProperties(ok, fwSummary, vid, pid);

    // Crucial handoff step for macOS Monterey / Ventura / Sonoma / Sequoia (Darwin 21+):
    // Close our exclusive session on IOUSBHostDevice so user-space `bluetoothd` (via BlueToolFixup)
    // can open IOUSBHostDevice through AppleUSBHostUserClient and start standard HCI transport.
    cleanUpDeviceSession();

    if (!ok) {
        QCALog("Firmware setup failed for VID=0x%04x PID=0x%04x", vid, pid);
        return false;
    }

    QCALog("Handoff complete for VID=0x%04x PID=0x%04x -> Bluetooth USB Host Controller (%s)",
           vid, pid, fwSummary);
    return true;
}

void QCABluetoothFirmware::stop(IOService *provider) {
    QCADbg("Stopping QCABluetoothFirmware service");
    cleanUpDeviceSession();
    super::stop(provider);
}

void QCABluetoothFirmware::publishNativeControllerProperties(bool loaded, const char *fwSummary, uint16_t vid, uint16_t pid) {
    if (!m_pDevice) {
        return;
    }

    m_pDevice->setProperty("FirmwareLoaded", loaded ? kOSBooleanTrue : kOSBooleanFalse);
    setProperty("FirmwareLoaded", loaded ? kOSBooleanTrue : kOSBooleanFalse);
    setProperty("USBVendorID", static_cast<uint64_t>(vid), 16);
    setProperty("USBProductID", static_cast<uint64_t>(pid), 16);

    if (fwSummary && fwSummary[0] != '\0') {
        m_pDevice->setProperty("QCAFirmwareSummary", fwSummary);
        setProperty("QCAFirmwareSummary", fwSummary);
    }

    // Monterey 12 / Ventura 13 / Sonoma 14 / Sequoia 15+ (Darwin 21+) compatibility:
    // Renaming the USB node to "Bluetooth USB Host Controller" matches IntelBluetoothFirmware's
    // handoff convention so BlueToolFixup + macOS bluetoothd recognize third-party USB HCI hardware.
    if (loaded && version_major >= 21) {
        m_pDevice->setName("Bluetooth USB Host Controller");
    }
}

void QCABluetoothFirmware::cleanUpDeviceSession() {
    if (m_pDevice) {
        if (m_pDevice->isOpen(this)) {
            m_pDevice->close(this);
        }
        OSSafeReleaseNULL(m_pDevice);
    }
}

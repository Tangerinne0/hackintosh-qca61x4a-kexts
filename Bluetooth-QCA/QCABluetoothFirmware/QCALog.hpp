#pragma once

#include <IOKit/IOLib.h>

extern bool gQCABTDebugLogging;

#define QCALog(fmt, ...) \
    IOLog("QCABluetoothFirmware: " fmt "\n", ##__VA_ARGS__)

#define QCADbg(fmt, ...) \
    do { \
        if (gQCABTDebugLogging) { \
            IOLog("QCABluetoothFirmware [DBG]: " fmt "\n", ##__VA_ARGS__); \
        } \
    } while (0)

#pragma once
#include <stdint.h>
#include <stddef.h>
#include "../shared/Ath10kSupplicant.hpp"
#include "Ath10kKernelCrypto.hpp"

namespace Ath10k {

struct AutoConnectState {
    bool enabled = false;
    bool pausedByUser = false;
    bool secure = false;
    bool pmkReady = false;
    bool hasExplicitBSSID = false;
    bool hiddenSSID = false;

    uint8_t ssid[32]{};
    uint8_t ssidLength = 0;
    uint8_t passphrase[64]{};
    uint8_t passphraseLength = 0;
    uint8_t pmk[32]{};
    uint8_t targetBSSID[6]{};

    bool activeSession = false;
    bool keysSubmitted = false;
    bool m4Sent = false;
    bool authorized = false;
    uint8_t pendingEAPOL[160]{};
    uint16_t pendingEAPOLLength = 0;
    uint64_t pairwiseStartMs = 0;

    uint64_t nextAttemptMs = 0;
    uint64_t lastScanTriggerMs = 0;
    uint32_t attempts = 0;
    const char *status = "disabled";

    AthSecurity::Supplicant<AthKernelCrypto::KernelCrypto> supplicant{};

    void resetSession() {
        activeSession = false;
        keysSubmitted = false;
        m4Sent = false;
        authorized = false;
        pendingEAPOLLength = 0;
        pairwiseStartMs = 0;
        AthSecurity::wipe(pendingEAPOL, sizeof(pendingEAPOL));
        supplicant.reset();
    }

    void wipeAll() {
        resetSession();
        enabled = false;
        pmkReady = false;
        passphraseLength = 0;
        AthSecurity::wipe(passphrase, sizeof(passphrase));
        AthSecurity::wipe(pmk, sizeof(pmk));
        status = "stopped";
    }
};

} // namespace Ath10k

#include "Ath10kPCIDevice.hpp"
#include <IOKit/IOLib.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>

namespace {

inline int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

// Decodes URL-style %XX escapes so boot-args like ath10k_ssid=My%20Home%20WiFi work cleanly.
size_t decodePercentEscaped(const char *src, uint8_t *dst, size_t maxDst) {
    if (!src || !dst || !maxDst) return 0;
    size_t out = 0;
    for (size_t i = 0; src[i] != '\0'; ++i) {
        if (out >= maxDst) return 0; // overflow -> reject
        if (src[i] == '%' && src[i + 1] != '\0' && src[i + 2] != '\0') {
            int hi = hexDigit(src[i + 1]);
            int lo = hexDigit(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[out++] = static_cast<uint8_t>((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        dst[out++] = static_cast<uint8_t>(src[i]);
    }
    return out;
}

bool parseHexBytes(const char *hex, uint8_t *out, size_t exactBytes) {
    if (!hex || !out) return false;
    size_t idx = 0;
    for (size_t i = 0; i < exactBytes; ++i) {
        while (hex[idx] == ':' || hex[idx] == '-') ++idx;
        int hi = hexDigit(hex[idx]);
        int lo = hi >= 0 ? hexDigit(hex[idx + 1]) : -1;
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
        idx += 2;
    }
    return hex[idx] == '\0';
}

size_t readOSBytes(OSObject *obj, uint8_t *dst, size_t maxBytes) {
    if (auto *str = OSDynamicCast(OSString, obj)) {
        const char *c = str->getCStringNoCopy();
        if (!c) return 0;
        size_t len = strlen(c);
        if (!len || len > maxBytes) return 0;
        bcopy(c, dst, len);
        return len;
    }
    if (auto *data = OSDynamicCast(OSData, obj)) {
        unsigned int len = data->getLength();
        if (!len || len > maxBytes) return 0;
        bcopy(data->getBytesNoCopy(), dst, len);
        return len;
    }
    return 0;
}

} // namespace

void Ath10kPCIDevice::publishAutoConnectProperties() {
    setProperty("Ath10kAutoConnectEnabled", _autoConnect.enabled);
    setProperty("Ath10kAutoConnectPausedByUser", _autoConnect.pausedByUser);
    setProperty("Ath10kAutoConnectSecure", _autoConnect.secure);
    setProperty("Ath10kAutoConnectActiveSession", _autoConnect.activeSession);
    setProperty("Ath10kAutoConnectAttempts", _autoConnect.attempts, 32);
    setProperty("Ath10kAutoConnectStatus", _autoConnect.status ? _autoConnect.status : "unknown");
}

void Ath10kPCIDevice::initAutoConnectConfig() {
    _autoConnect.wipeAll();
    _autoConnect.pausedByUser = false;
    _autoConnect.status = "disabled";

    int dummy = 0;
    if (PE_parse_boot_argn("-ath10knoauto", &dummy, sizeof(dummy))) {
        _autoConnect.status = "disabled-by-bootarg";
        IOLog("Ath10kMac: AutoConnect disabled via -ath10knoauto\n");
        publishAutoConnectProperties();
        return;
    }

    // 1. Check NVRAM boot-args first (ath10k_ssid=... ath10k_psk=... / ath10k_pmk=... / ath10k_open=1)
    char bootSSID[100]{};
    if (PE_parse_boot_argn("ath10k_ssid", bootSSID, sizeof(bootSSID))) {
        size_t slen = decodePercentEscaped(bootSSID, _autoConnect.ssid, 32);
        AthSecurity::wipe(bootSSID, sizeof(bootSSID));
        if (slen >= 1 && slen <= 32) {
            _autoConnect.ssidLength = static_cast<uint8_t>(slen);
            char hexPMK[68]{};
            char bootPSK[196]{};
            int openFlag = 0;
            if (PE_parse_boot_argn("ath10k_pmk", hexPMK, sizeof(hexPMK)) &&
                parseHexBytes(hexPMK, _autoConnect.pmk, 32)) {
                _autoConnect.secure = true;
                _autoConnect.pmkReady = true;
                _autoConnect.enabled = true;
                _autoConnect.status = "configured-bootarg-pmk";
            } else if (PE_parse_boot_argn("ath10k_psk", bootPSK, sizeof(bootPSK))) {
                size_t plen = decodePercentEscaped(bootPSK, _autoConnect.passphrase, 63);
                if (plen >= 8 && plen <= 63) {
                    _autoConnect.passphraseLength = static_cast<uint8_t>(plen);
                    _autoConnect.secure = true;
                    _autoConnect.enabled = true;
                    _autoConnect.status = "configured-bootarg-psk";
                } else {
                    _autoConnect.status = "invalid-bootarg-psk-length";
                }
            } else if (PE_parse_boot_argn("ath10k_open", &openFlag, sizeof(openFlag)) && openFlag == 1) {
                _autoConnect.secure = false;
                _autoConnect.enabled = true;
                _autoConnect.status = "configured-bootarg-open";
            }
            AthSecurity::wipe(hexPMK, sizeof(hexPMK));
            AthSecurity::wipe(bootPSK, sizeof(bootPSK));
        }
    }

    // 2. Fall back to Info.plist / OpenCore DeviceProperties
    if (!_autoConnect.enabled) {
        OSObject *autoProp = getProperty("Ath10kAutoConnect");
        OSObject *ssidObj = getProperty("Ath10kAutoSSID");
        const bool explicitEnable = (autoProp == kOSBooleanTrue);
        const bool explicitDisable = (autoProp == kOSBooleanFalse);
        if (!explicitDisable && (explicitEnable || ssidObj != nullptr)) {
            size_t slen = readOSBytes(ssidObj, _autoConnect.ssid, 32);
            if (slen >= 1 && slen <= 32) {
                _autoConnect.ssidLength = static_cast<uint8_t>(slen);

                if (auto *bssidData = OSDynamicCast(OSData, getProperty("Ath10kAutoBSSID"))) {
                    if (bssidData->getLength() == 6) {
                        bcopy(bssidData->getBytesNoCopy(), _autoConnect.targetBSSID, 6);
                        _autoConnect.hasExplicitBSSID = true;
                    }
                } else if (auto *bssidStr = OSDynamicCast(OSString, getProperty("Ath10kAutoBSSID"))) {
                    if (parseHexBytes(bssidStr->getCStringNoCopy(), _autoConnect.targetBSSID, 6)) {
                        _autoConnect.hasExplicitBSSID = true;
                    }
                }
                if (getProperty("Ath10kAutoHidden") == kOSBooleanTrue) {
                    _autoConnect.hiddenSSID = true;
                }

                OSObject *pmkObj = getProperty("Ath10kAutoPMK");
                OSObject *passObj = getProperty("Ath10kAutoPassword");
                if (!passObj) passObj = getProperty("Ath10kConnectPassword");
                const bool isOpen = (getProperty("Ath10kAutoOpen") == kOSBooleanTrue);

                bool gotPMK = false;
                if (auto *pmkData = OSDynamicCast(OSData, pmkObj)) {
                    if (pmkData->getLength() == 32) {
                        bcopy(pmkData->getBytesNoCopy(), _autoConnect.pmk, 32);
                        gotPMK = true;
                    }
                } else if (auto *pmkStr = OSDynamicCast(OSString, pmkObj)) {
                    gotPMK = parseHexBytes(pmkStr->getCStringNoCopy(), _autoConnect.pmk, 32);
                }

                if (gotPMK) {
                    _autoConnect.secure = true;
                    _autoConnect.pmkReady = true;
                    _autoConnect.enabled = true;
                    _autoConnect.status = "configured-plist-pmk";
                } else if (passObj) {
                    size_t plen = readOSBytes(passObj, _autoConnect.passphrase, 63);
                    if (plen >= 8 && plen <= 63) {
                        _autoConnect.passphraseLength = static_cast<uint8_t>(plen);
                        _autoConnect.secure = true;
                        _autoConnect.enabled = true;
                        _autoConnect.status = "configured-plist-psk";
                    } else {
                        _autoConnect.status = "invalid-plist-psk-length";
                    }
                } else if (isOpen) {
                    _autoConnect.secure = false;
                    _autoConnect.enabled = true;
                    _autoConnect.status = "configured-plist-open";
                } else if (explicitEnable) {
                    _autoConnect.status = "missing-psk-or-open-flag";
                }
            } else if (explicitEnable) {
                _autoConnect.status = "missing-or-invalid-ssid";
            }
        }
    }

    if (_autoConnect.enabled) {
        IOLog("Ath10kMac: AutoConnect armed (mode=%s, ssid-bytes=%u, status=%s)\n",
              _autoConnect.secure ? "WPA2-PSK" : "OPEN",
              _autoConnect.ssidLength,
              _autoConnect.status);
    }
    publishAutoConnectProperties();
}

const char *Ath10kPCIDevice::serviceAutoConnect(UInt64 nowMs) {
    if (!_autoConnect.enabled || _autoConnect.pausedByUser) return nullptr;
    if (_controlOwner != nullptr) {
        if (_autoConnect.activeSession) {
            _autoConnect.resetSession();
            _autoConnect.status = "yielded-to-userclient";
            publishAutoConnectProperties();
        }
        return nullptr;
    }
    if (!_wmiLive.active || powerIOBlocked() || _dmaQuarantine) return nullptr;

    auto &s = _connection;

    // 1. Monitor active kernel-managed session
    if (_autoConnect.activeSession) {
        if (s.stage == Ath10k::LinkStage::Disabled && s.disconnect == Ath10k::DisconnectStage::None) {
            _autoConnect.resetSession();
            _autoConnect.nextAttemptMs = nowMs + 3000;
            _autoConnect.status = "disconnected-retrying";
            publishAutoConnectProperties();
            return nullptr;
        }

        if (!s.secure) {
            if (s.stage == Ath10k::LinkStage::Connected && _networkLinkUp &&
                (!_autoConnect.status || strcmp(_autoConnect.status, "connected-open") != 0)) {
                _autoConnect.status = "connected-open";
                publishAutoConnectProperties();
            }
            return nullptr;
        }

        if (s.stage != Ath10k::LinkStage::Connected || s.cancelRequested || s.disconnect != Ath10k::DisconnectStage::None) {
            return nullptr;
        }

        // Expire stale unauthenticated pairwise rekey M1 attempts without dropping the link
        if (_autoConnect.supplicant.pairwisePending() && _autoConnect.pairwiseStartMs &&
            nowMs >= _autoConnect.pairwiseStartMs && nowMs - _autoConnect.pairwiseStartMs >= 5000) {
            _autoConnect.supplicant.cancelPairwiseAttempt();
            _autoConnect.pairwiseStartMs = 0;
        }

        // Drain incoming EAPOL frames
        using Sup = AthSecurity::Supplicant<AthKernelCrypto::KernelCrypto>;
        for (unsigned iter = 0; iter < 4 && s.eapolCount > 0; ++iter) {
            // During steady-state (portAuthorized && securityPhase==5), defer rekey frames if WMI maintenance is busy
            if (s.portAuthorized && s.securityPhase == 5 &&
                (s.stats.step || s.maintenance.step || s.radio.step ||
                 s.csa.phase != Ath10k::ChannelSwitchPhase::Idle ||
                 s.wmiOwned || s.rekeyKind || _autoConnect.pendingEAPOLLength != 0)) {
                break;
            }

            const UInt32 idx = s.eapolRead;
            const UInt16 frameLen = s.eapolLength[idx];
            const Sup::Result res = _autoConnect.supplicant.receive(s.eapolFrames[idx], frameLen);
            AthSecurity::wipe(s.eapolFrames[idx], 512);
            s.eapolLength[idx] = 0;
            s.eapolRead = (idx + 1) % 4;
            --s.eapolCount;

            if (_autoConnect.supplicant.pairwisePending() && !_autoConnect.pairwiseStartMs) {
                _autoConnect.pairwiseStartMs = nowMs ? nowMs : 1;
            } else if (!_autoConnect.supplicant.pairwisePending()) {
                _autoConnect.pairwiseStartMs = 0;
            }

            if (res == Sup::Fatal) {
                IOLog("Ath10kMac: AutoConnect WPA2 handshake failed: %s\n", _autoConnect.supplicant.error);
                _autoConnect.status = "wpa2-handshake-failed";
                s.error = "auto-wpa2-handshake-failed";
                s.cancelRequested = true;
                _autoConnect.resetSession();
                _autoConnect.nextAttemptMs = nowMs + 8000;
                publishAutoConnectProperties();
                return nullptr;
            }

            if (res == Sup::Keys) {
                const uint8_t *k = _autoConnect.supplicant.keys;
                if (k[32] > 3 || s.securityPhase != 0 || s.portAuthorized) {
                    AthSecurity::wipe(_autoConnect.supplicant.keys, sizeof(_autoConnect.supplicant.keys));
                    s.error = "auto-wpa2-key-state-error";
                    s.cancelRequested = true;
                    _autoConnect.resetSession();
                    _autoConnect.nextAttemptMs = nowMs + 5000;
                    return nullptr;
                }
                bcopy(k, s.temporalKey, 16);
                bcopy(k + 16, s.groupKey, 16);
                s.groupIndex = k[32];
                bcopy(k + 33, s.groupRSC, 6);
                UInt64 pn = 0;
                for (unsigned j = 0; j < 6; ++j) pn |= UInt64(s.groupRSC[j]) << (8 * j);
                for (auto &v : s.groupPN) v = pn;
                s.securityPhase = 1;
                s.submitted = false;
                _autoConnect.keysSubmitted = true;
                AthSecurity::wipe(_autoConnect.supplicant.keys, sizeof(_autoConnect.supplicant.keys));
            } else if (res == Sup::GroupKeys || res == Sup::PairKeys) {
                const uint8_t *k = _autoConnect.supplicant.keys;
                const bool pair = (res == Sup::PairKeys);
                bool valid = (k[32] <= 3 && s.portAuthorized && s.securityPhase == 5 && !s.wmiOwned && !s.rekeyKind);
                bool sameGroup = valid && s.groupInstalled[k[32]] && AthSecurity::equal(k + 16, s.installedGroups[k[32]], 16);
                if (valid && pair && AthSecurity::equal(k, s.installedPair, 16)) valid = false;
                for (unsigned g = 0; valid && g < 4; ++g) {
                    if (s.groupInstalled[g] && AthSecurity::equal(k + 16, s.installedGroups[g], 16) && g != k[32]) valid = false;
                }
                if (valid && sameGroup && (!pair || k[32] != s.groupIndex)) valid = false;

                if (valid) {
                    bcopy(k, s.temporalKey, 16);
                    bcopy(k + 16, s.groupKey, 16);
                    s.groupIndex = k[32];
                    bcopy(k + 33, s.groupRSC, 6);
                    if (!_wmiScan.completed) _wmiScan.cancelRequested = true;
                    s.rekeyKind = pair ? 2 : 1;
                    s.rekeySkipGroup = pair && sameGroup;
                    s.securityPhase = pair ? 1 : 2;
                    s.portAuthorized = false;
                    s.submitted = false;
                    s.authorizeRequested = false;
                    s.securityAck = false;
                    s.sinceMs = nowMs;
                }
                AthSecurity::wipe(_autoConnect.supplicant.keys, sizeof(_autoConnect.supplicant.keys));
            }

            if (res == Sup::Reply || res == Sup::Keys || res == Sup::GroupKeys || res == Sup::PairKeys) {
                if (_autoConnect.supplicant.outputLength <= sizeof(_autoConnect.pendingEAPOL)) {
                    bcopy(_autoConnect.supplicant.output, _autoConnect.pendingEAPOL, _autoConnect.supplicant.outputLength);
                    _autoConnect.pendingEAPOLLength = static_cast<uint16_t>(_autoConnect.supplicant.outputLength);
                }
            }
        }

        // Transmit pending EAPOL reply (M2 at phase 0, M4 at phase 3, or Rekey ACK at phase 5)
        if (_autoConnect.pendingEAPOLLength > 0 &&
            !s.rekeyKind &&
            (!_autoConnect.keysSubmitted || s.securityPhase == 3 || s.securityPhase == 5) &&
            (s.securityPhase == 0 || s.securityPhase == 3 || s.securityPhase == 5) &&
            !s.maintenance.step && !s.radio.blocked && !s.radio.powerBlocked &&
            !s.radio.appliedPS && !s.csa.blocked && !s.txOwned && !s.dataPending && !s.txPauseMask)
        {
            s.eapolTxFailed = false;
            const char *txErr = submitNetworkPacket(_autoConnect.pendingEAPOL, _autoConnect.pendingEAPOLLength, false, nowMs);
            if (txErr) return txErr;
            IOLog("Ath10kMac: AutoConnect EAPOL TX bytes=%u security-phase=%u\n",
                  _autoConnect.pendingEAPOLLength, s.securityPhase);
            AthSecurity::wipe(_autoConnect.pendingEAPOL, sizeof(_autoConnect.pendingEAPOL));
            _autoConnect.pendingEAPOLLength = 0;
            if (_autoConnect.keysSubmitted && !_autoConnect.m4Sent) {
                _autoConnect.m4Sent = true;
            }
        }

        // Request port authorization once M4 has been transmitted and acknowledged by CE4/HTT
        if (_autoConnect.m4Sent && !_autoConnect.authorized &&
            s.securityPhase == 3 && s.lastTxEAPOL &&
            !s.txOwned && s.txComplete && !s.txStatus && !s.eapolTxFailed)
        {
            s.authorizeRequested = true;
            _autoConnect.authorized = true;
            _autoConnect.status = "authorizing-port";
            publishAutoConnectProperties();
        }

        if (s.portAuthorized && _networkLinkUp && s.securityPhase == 5) {
            if (!_autoConnect.status || strcmp(_autoConnect.status, "connected-wpa2") != 0) {
                _autoConnect.status = "connected-wpa2";
                IOLog("Ath10kMac: AutoConnect WPA2 link UP (channel=%u, DHCP ready)\n", s.operatingChannel);
                publishAutoConnectProperties();
            }
        }
        return nullptr;
    }

    // 2. Idle: initiate scan / association when interface & initial scan are ready
    if (s.stage != Ath10k::LinkStage::Disabled || s.disconnect != Ath10k::DisconnectStage::None) {
        return nullptr;
    }
    if (!_networkEnabled) {
        _autoConnect.status = "waiting-interface-enable";
        return nullptr;
    }
    if (_wmiEvents.rfKill || !_wmiScan.completed || _wmiScan.failed || _wmiScan.cancelRequested) {
        return nullptr;
    }
    if (nowMs < _autoConnect.nextAttemptMs) {
        return nullptr;
    }

    // Find the strongest matching BSS in _wmiBSS
    int bestIdx = -1;
    UInt32 bestScore = 0;
    for (UInt32 i = 0; i < _wmiBSS.count; ++i) {
        const auto &b = _wmiBSS.entries[i];
        if (_autoConnect.hasExplicitBSSID && !Ath10k::sameMAC(b.bssid, _autoConnect.targetBSSID)) {
            continue;
        }
        if (!(_autoConnect.hiddenSSID && _autoConnect.hasExplicitBSSID && b.hidden)) {
            if (b.ssidLength != _autoConnect.ssidLength) continue;
            if (!AthSecurity::equal(b.ssid, _autoConnect.ssid, _autoConnect.ssidLength)) continue;
        }
        if (_autoConnect.secure) {
            if (!b.privacy || !AthSecurity::supportsWPA2(b.rsn, b.rsnLength)) continue;
        } else {
            if (b.privacy || b.rsnPresent || b.wpaPresent) continue;
        }
        const UInt32 ch = b.advertisedChannel ? b.advertisedChannel : b.rxChannel;
        if (!Ath10k::wmiScanChannelAllowed(ch) || !Ath10k::wmiScanChannelAllowed(b.rxChannel)) continue;
        if (Ath10k::channelNeedsDFS(ch) && !_regulatory.stationDFS) continue;

        // Prefer non-DFS channels slightly, then highest SNR
        const UInt32 score = (Ath10k::channelNeedsDFS(ch) ? 0u : 1000u) + b.snr;
        if (bestIdx < 0 || score > bestScore) {
            bestIdx = static_cast<int>(i);
            bestScore = score;
        }
    }

    if (bestIdx < 0) {
        _autoConnect.status = "ssid-not-found-rescanning";
        _autoConnect.nextAttemptMs = nowMs + 6000;
        if (nowMs - _autoConnect.lastScanTriggerMs >= 6000 &&
            !s.stats.step && !s.maintenance.step && !s.radio.step &&
            s.csa.phase == Ath10k::ChannelSwitchPhase::Idle &&
            !s.wmiOwned && !s.txOwned && !_wmi.credits.outstanding)
        {
            const UInt32 generation = _wmiScan.generation + 1;
            Ath10k::resetInPlace(_wmiScan);
            _wmiScan.generation = generation;
            _wmiScan.id = 0xa000 | ((0x36 + generation) & 0xfff);
            Ath10k::resetInPlace(_wmiBSS);
            _autoConnect.lastScanTriggerMs = nowMs;
            publishAutoConnectProperties();
        }
        return nullptr;
    }

    const auto &chosen = _wmiBSS.entries[bestIdx];

    // Lazily derive PMK once on the workloop if configured via passphrase
    if (_autoConnect.secure && !_autoConnect.pmkReady) {
        if (!AthKernelCrypto::deriveWPA2PMK(
                _autoConnect.passphrase, _autoConnect.passphraseLength,
                _autoConnect.ssid, _autoConnect.ssidLength,
                _autoConnect.pmk))
        {
            _autoConnect.enabled = false;
            _autoConnect.status = "pmk-derivation-failed";
            publishAutoConnectProperties();
            return nullptr;
        }
        _autoConnect.pmkReady = true;
        AthSecurity::wipe(_autoConnect.passphrase, sizeof(_autoConnect.passphrase));
        _autoConnect.passphraseLength = 0;
    }

    // Validate BSS parameters via selectOpenBSS before committing
    const UInt32 savedDisconnectCount = s.disconnectCount;
    s.regulatory = _regulatory;
    s.hiddenSSID = _autoConnect.hiddenSSID && chosen.hidden;
    s.secure = _autoConnect.secure;
    s.ssidLength = _autoConnect.ssidLength;
    bcopy(chosen.bssid, s.bssid, 6);
    bcopy(_autoConnect.ssid, s.ssid, _autoConnect.ssidLength);
    bcopy(_wmiInit.mac, s.local, 6);
    s.firmwareHT = _wmi.htCapability;
    s.firmwareVHT = _wmi.vhtCapability;
    s.rfChains = static_cast<UInt8>(_wmiInit.requestedChainMask == 1 ? 1 : 2);

    const char *bssErr = Ath10k::selectOpenBSS(s, _wmiBSS);
    if (bssErr) {
        IOLog("Ath10kMac: AutoConnect candidate BSS rejected (%s), retrying later\n", bssErr);
        Ath10k::resetDisconnected(s);
        s.disconnectCount = savedDisconnectCount;
        _autoConnect.status = bssErr;
        _autoConnect.nextAttemptMs = nowMs + 6000;
        publishAutoConnectProperties();
        return nullptr;
    }

    if (_autoConnect.secure) {
        uint8_t nonce[32]{};
        bool ok = AthKernelCrypto::KernelCrypto::random(nonce, sizeof(nonce)) &&
                  _autoConnect.supplicant.begin(_autoConnect.pmk, nonce, _wmiInit.mac, chosen.bssid, chosen.rsn, chosen.rsnLength);
        AthSecurity::wipe(nonce, sizeof(nonce));
        if (!ok) {
            Ath10k::resetDisconnected(s);
            s.disconnectCount = savedDisconnectCount;
            _autoConnect.status = "supplicant-init-failed";
            _autoConnect.nextAttemptMs = nowMs + 6000;
            publishAutoConnectProperties();
            return nullptr;
        }
    }

    _autoConnect.activeSession = true;
    _autoConnect.keysSubmitted = false;
    _autoConnect.m4Sent = false;
    _autoConnect.authorized = false;
    _autoConnect.pendingEAPOLLength = 0;
    _autoConnect.pairwiseStartMs = 0;
    ++_autoConnect.attempts;
    _autoConnect.status = "associating";

    s.error = "none";
    s.stage = Ath10k::LinkStage::Scan;
    IOLog("Ath10kMac: AutoConnect associating to BSSID %02x:%02x:%02x:%02x:%02x:%02x (channel=%u, snr=%u, attempt=%u)\n",
          chosen.bssid[0], chosen.bssid[1], chosen.bssid[2],
          chosen.bssid[3], chosen.bssid[4], chosen.bssid[5],
          s.operatingChannel, chosen.snr, _autoConnect.attempts);
    publishConnection();
    publishAutoConnectProperties();
    return nullptr;
}

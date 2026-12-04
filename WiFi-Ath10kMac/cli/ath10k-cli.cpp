// ath10k-cli: Pure IOKit CLI utility for macOS Recovery Terminal & headless Wi-Fi control
// Links only IOKit + Security (CommonCrypto is part of libSystem), no Cocoa/AppKit required.

#include <IOKit/IOKitLib.h>
#include <CommonCrypto/CommonHMAC.h>
#include <CommonCrypto/CommonCryptor.h>
#include <CommonCrypto/CommonKeyDerivation.h>
#include <Security/Security.h>
#include <signal.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../src/shared/Ath10kControl.hpp"
#include "../src/shared/Ath10kSupplicant.hpp"

struct CliMacCrypto {
    static bool random(uint8_t *p, size_t n) {
        return SecRandomCopyBytes(kSecRandomDefault, n, p) == errSecSuccess;
    }
    static bool hmac(const uint8_t *k, size_t kl, const uint8_t *p, size_t n, uint8_t *out) {
        CCHmac(kCCHmacAlgSHA1, k, kl, p, n, out);
        return true;
    }
    static bool decrypt(const uint8_t *key, const uint8_t *in, uint8_t *out) {
        size_t done = 0;
        return CCCrypt(kCCDecrypt, kCCAlgorithmAES, kCCOptionECBMode, key, 16, nullptr, in, 16, out, 16, &done) == kCCSuccess && done == 16;
    }
};

static volatile sig_atomic_t gStopRequested = 0;
static void handleSignal(int) { gStopRequested = 1; }

static kern_return_t callDriver(io_connect_t conn, uint32_t op, AthControl::Request *in, AthControl::Response *out) {
    AthControl::Request empty{};
    if (!in) in = &empty;
    in->version = AthControl::version;
    in->operation = op;
    AthControl::Response tmp{};
    if (!out) out = &tmp;
    size_t outSize = sizeof(*out);
    kern_return_t kr = IOConnectCallStructMethod(conn, 0, in, sizeof(*in), out, &outSize);
    if (kr == KERN_SUCCESS && (outSize != sizeof(*out) || out->version != AthControl::version)) {
        return kIOReturnBadMessageID;
    }
    return kr;
}

static io_connect_t openDriver() {
    io_service_t svc = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("Ath10kPCIDevice"));
    if (!svc) {
        std::fprintf(stderr, "[ERROR] Ath10kPCIDevice not found in IORegistry (is Ath10kMac.kext loaded?).\n");
        return IO_OBJECT_NULL;
    }
    io_connect_t conn = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), AthControl::clientType, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) {
        std::fprintf(stderr, "[ERROR] IOServiceOpen failed: 0x%x (run as root or logged-in user).\n", kr);
        return IO_OBJECT_NULL;
    }
    return conn;
}

static bool waitForScan(io_connect_t conn, bool triggerNew) {
    AthControl::Response st{};
    if (callDriver(conn, AthControl::Status, nullptr, &st) != KERN_SUCCESS) return false;
    if (triggerNew && (st.flags & 2)) {
        AthControl::Request req{};
        req.index = 0;
        callDriver(conn, AthControl::Scan, &req, nullptr);
        usleep(250000);
    }
    std::printf("Waiting for Wi-Fi scan to complete");
    std::fflush(stdout);
    for (int i = 0; i < 450 && !gStopRequested; ++i) {
        if (callDriver(conn, AthControl::Status, nullptr, &st) != KERN_SUCCESS) return false;
        if (st.flags & 2) {
            std::printf(" done (%u APs).\n", st.count);
            return true;
        }
        if ((i % 10) == 0) { std::printf("."); std::fflush(stdout); }
        usleep(100000);
    }
    std::printf(" timed out.\n");
    return false;
}

static int cmdStatus(io_connect_t conn) {
    AthControl::Response st{}, info{};
    if (callDriver(conn, AthControl::Status, nullptr, &st) != KERN_SUCCESS ||
        callDriver(conn, AthControl::Info, nullptr, &info) != KERN_SUCCESS) {
        std::fprintf(stderr, "[ERROR] Failed to query driver status.\n");
        return 1;
    }
    char ssid[33]{};
    uint8_t slen = info.data[32] <= 32 ? info.data[32] : 32;
    std::memcpy(ssid, info.data + 33, slen);
    uint32_t chan = 0;
    int32_t rssi = 0;
    std::memcpy(&chan, info.data + 8, 4);
    std::memcpy(&rssi, info.data + 12, 4);

    std::printf("Driver version : %s\n", reinterpret_cast<const char *>(info.data + 68));
    std::printf("Runtime active : %s (error: %s)\n", (st.flags & 1) ? "yes" : "no", st.error);
    std::printf("Ethernet link  : %s\n", (st.flags & 4) ? "UP (DHCP active)" : "DOWN");
    std::printf("Stage / Phase  : stage=%u, securityPhase=%u\n", st.stage, st.phase);
    std::printf("Station MAC    : %02x:%02x:%02x:%02x:%02x:%02x\n",
                st.local[0], st.local[1], st.local[2], st.local[3], st.local[4], st.local[5]);
    if (slen > 0) {
        std::printf("Connected SSID : %s (%02x:%02x:%02x:%02x:%02x:%02x, ch %u, RSSI %d dBm)\n",
                    ssid, st.bssid[0], st.bssid[1], st.bssid[2], st.bssid[3], st.bssid[4], st.bssid[5],
                    chan, rssi);
    }
    return 0;
}

static int cmdScan(io_connect_t conn, bool forceRescan) {
    if (!waitForScan(conn, forceRescan)) return 1;
    AthControl::Response st{};
    if (callDriver(conn, AthControl::Status, nullptr, &st) != KERN_SUCCESS) return 1;

    std::printf("%-3s %-32s %-18s %-4s %-7s %s\n", "#", "SSID", "BSSID", "CH", "RSSI", "SECURITY");
    for (uint32_t i = 0; i < st.count; ++i) {
        AthControl::Request q{};
        AthControl::Response r{};
        q.index = i;
        if (callDriver(conn, AthControl::BSS, &q, &r) != KERN_SUCCESS || r.length < 44) continue;
        char ssid[33]{};
        uint8_t slen = r.data[0] <= 32 ? r.data[0] : 32;
        std::memcpy(ssid, r.data + 8, slen);
        uint16_t rsnLen = static_cast<uint16_t>(r.data[42] | (uint16_t(r.data[43]) << 8));
        int32_t snr = 0;
        if (r.length >= 44u + rsnLen + 4u) {
            uint32_t rawSnr = 0;
            std::memcpy(&rawSnr, r.data + 44 + rsnLen, 4);
            snr = static_cast<int32_t>(rawSnr) - 95;
        }
        char bssid[18]{};
        std::snprintf(bssid, sizeof(bssid), "%02x:%02x:%02x:%02x:%02x:%02x",
                      r.data[2], r.data[3], r.data[4], r.data[5], r.data[6], r.data[7]);
        const char *sec = r.data[1] ? (r.data[41] ? "WPA2-AES" : "Unsupported") : "OPEN";
        std::printf("%-3u %-32s %-18s %-4u %-7d %s\n",
                    i, slen ? ssid : "<hidden>", bssid, r.data[40], snr, sec);
    }
    return 0;
}

static int cmdDisconnect(io_connect_t conn) {
    AthControl::Response st{};
    if (callDriver(conn, AthControl::Status, nullptr, &st) != KERN_SUCCESS) return 1;
    if (st.stage == 0) {
        std::printf("Already disconnected.\n");
        return 0;
    }
    kern_return_t kr = callDriver(conn, AthControl::Disconnect, nullptr, nullptr);
    if (kr != KERN_SUCCESS) {
        kr = callDriver(conn, AthControl::Cancel, nullptr, nullptr);
    }
    if (kr != KERN_SUCCESS) {
        std::fprintf(stderr, "[ERROR] Disconnect rejected: 0x%x\n", kr);
        return 1;
    }
    for (int i = 0; i < 60; ++i) {
        usleep(100000);
        if (callDriver(conn, AthControl::Status, nullptr, &st) == KERN_SUCCESS && st.stage == 0 && !(st.flags & 64)) {
            std::printf("Disconnected cleanly.\n");
            return 0;
        }
    }
    std::printf("Disconnect initiated.\n");
    return 0;
}

static int cmdConnect(io_connect_t conn, const char *targetSSID, const char *password, bool daemonize) {
    size_t ssidLen = std::strlen(targetSSID);
    if (ssidLen < 1 || ssidLen > 32) {
        std::fprintf(stderr, "[ERROR] SSID must be 1..32 bytes.\n");
        return 1;
    }
    const bool wantWPA2 = (password != nullptr && password[0] != '\0');
    size_t passLen = wantWPA2 ? std::strlen(password) : 0;
    if (wantWPA2 && (passLen < 8 || passLen > 63)) {
        std::fprintf(stderr, "[ERROR] WPA2 passphrase must be 8..63 bytes.\n");
        return 1;
    }

    AthControl::Response st{};
    if (callDriver(conn, AthControl::Status, nullptr, &st) != KERN_SUCCESS) return 1;
    if (st.stage != 0) {
        std::printf("Existing connection detected; disconnecting first...\n");
        cmdDisconnect(conn);
    }

    if (!waitForScan(conn, false)) return 1;
    if (callDriver(conn, AthControl::Status, nullptr, &st) != KERN_SUCCESS) return 1;

    int bestIdx = -1;
    uint32_t bestSnr = 0;
    AthControl::Response bestBSS{};
    for (uint32_t i = 0; i < st.count; ++i) {
        AthControl::Request q{};
        AthControl::Response r{};
        q.index = i;
        if (callDriver(conn, AthControl::BSS, &q, &r) != KERN_SUCCESS || r.length < 44) continue;
        if (r.data[0] != ssidLen || std::memcmp(r.data + 8, targetSSID, ssidLen) != 0) continue;
        if (wantWPA2 && (!r.data[1] || !r.data[41])) continue;
        if (!wantWPA2 && r.data[1]) continue;
        uint16_t rsnLen = static_cast<uint16_t>(r.data[42] | (uint16_t(r.data[43]) << 8));
        uint32_t snr = 0;
        if (r.length >= 44u + rsnLen + 4u) std::memcpy(&snr, r.data + 44 + rsnLen, 4);
        if (bestIdx < 0 || snr > bestSnr) {
            bestIdx = static_cast<int>(i);
            bestSnr = snr;
            bestBSS = r;
        }
    }

    if (bestIdx < 0) {
        std::printf("SSID '%s' not in initial cache, running fresh scan...\n", targetSSID);
        if (!waitForScan(conn, true) || callDriver(conn, AthControl::Status, nullptr, &st) != KERN_SUCCESS) return 1;
        for (uint32_t i = 0; i < st.count; ++i) {
            AthControl::Request q{};
            AthControl::Response r{};
            q.index = i;
            if (callDriver(conn, AthControl::BSS, &q, &r) != KERN_SUCCESS || r.length < 44) continue;
            if (r.data[0] != ssidLen || std::memcmp(r.data + 8, targetSSID, ssidLen) != 0) continue;
            if (wantWPA2 && (!r.data[1] || !r.data[41])) continue;
            if (!wantWPA2 && r.data[1]) continue;
            bestIdx = static_cast<int>(i);
            bestBSS = r;
            break;
        }
    }

    if (bestIdx < 0) {
        std::fprintf(stderr, "[ERROR] Compatible network '%s' not found.\n", targetSSID);
        return 1;
    }

    AthSecurity::Supplicant<CliMacCrypto> supplicant;
    const uint8_t *b = bestBSS.data;
    if (wantWPA2) {
        uint8_t pmk[32]{}, nonce[32]{};
        bool ok = CCKeyDerivationPBKDF(kCCPBKDF2, password, passLen, b + 8, b[0], kCCPRFHmacAlgSHA1, 4096, pmk, 32) == kCCSuccess;
        ok = ok && CliMacCrypto::random(nonce, 32);
        ok = ok && supplicant.begin(pmk, nonce, st.local, b + 2, b + 44, AthSecurity::le16(b + 42));
        AthSecurity::wipe(pmk, 32);
        AthSecurity::wipe(nonce, 32);
        if (!ok) {
            std::fprintf(stderr, "[ERROR] Failed to initialize WPA2 supplicant.\n");
            return 1;
        }
    }

    if (daemonize) {
        // Fork BEFORE opening the session-owning IOUserClient handle because Mach task ownership is checked per call!
        IOServiceClose(conn);
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 1;
        }
        if (pid > 0) {
            std::printf("Connecting to '%s' in background (PID %d). Run 'ath10k-cli status' in ~3s to verify DHCP link.\n",
                        targetSSID, static_cast<int>(pid));
            return 0;
        }
        setsid();
        conn = openDriver();
        if (conn == IO_OBJECT_NULL) return 1;
    }

    AthControl::Request creq{};
    creq.length = 8 + b[0];
    std::memcpy(creq.data, b, creq.length);
    kern_return_t kr = callDriver(conn, AthControl::Connect, &creq, nullptr);
    if (kr != KERN_SUCCESS) {
        std::fprintf(stderr, "[ERROR] Connect call failed: 0x%x\n", kr);
        return 1;
    }

    signal(SIGINT, handleSignal);
    signal(SIGTERM, handleSignal);

    bool keysSubmitted = false, m4Sent = false, authorized = false, reportedUp = false;
    uint8_t pending[160]{};
    size_t pendingLen = 0;

    if (!daemonize) {
        std::printf("Associating to '%s' (%02x:%02x:%02x:%02x:%02x:%02x, ch %u)...\n",
                    targetSSID, b[2], b[3], b[4], b[5], b[6], b[7], b[40]);
    }

    while (!gStopRequested) {
        AthControl::Response cur{};
        if (callDriver(conn, AthControl::Status, nullptr, &cur) != KERN_SUCCESS || !(cur.flags & 1)) {
            if (!daemonize) std::fprintf(stderr, "[ERROR] Driver runtime stopped (%s).\n", cur.error);
            break;
        }
        if (wantWPA2) {
            using S = AthSecurity::Supplicant<CliMacCrypto>;
            for (unsigned i = 0; i < 4; ++i) {
                AthControl::Response rx{};
                if (callDriver(conn, AthControl::ReceiveEAPOL, nullptr, &rx) != KERN_SUCCESS) break;
                auto res = supplicant.receive(rx.data, rx.length);
                if (res == S::Fatal) {
                    if (!daemonize) std::fprintf(stderr, "[ERROR] WPA2 fatal: %s\n", supplicant.error);
                    callDriver(conn, AthControl::Cancel, nullptr, nullptr);
                    return 1;
                }
                if (res == S::Keys) {
                    AthControl::Request kreq{};
                    kreq.length = 39;
                    std::memcpy(kreq.data, supplicant.keys, 39);
                    kern_return_t ikr = callDriver(conn, AthControl::InstallKeys, &kreq, nullptr);
                    AthSecurity::wipe(kreq.data, sizeof(kreq.data));
                    AthSecurity::wipe(supplicant.keys, sizeof(supplicant.keys));
                    if (ikr != KERN_SUCCESS) return 1;
                    keysSubmitted = true;
                } else if (res == S::GroupKeys || res == S::PairKeys) {
                    AthControl::Request rreq{};
                    rreq.length = 39;
                    std::memcpy(rreq.data, supplicant.keys, 39);
                    callDriver(conn, res == S::PairKeys ? AthControl::RekeyPair : AthControl::RekeyGroup, &rreq, nullptr);
                    AthSecurity::wipe(rreq.data, sizeof(rreq.data));
                    AthSecurity::wipe(supplicant.keys, sizeof(supplicant.keys));
                }
                if (res == S::Reply || res == S::Keys || res == S::GroupKeys || res == S::PairKeys) {
                    std::memcpy(pending, supplicant.output, supplicant.outputLength);
                    pendingLen = supplicant.outputLength;
                }
            }
            if (pendingLen && (!keysSubmitted || cur.phase == 3 || cur.phase == 5)) {
                AthControl::Request tx{};
                tx.length = static_cast<uint32_t>(pendingLen);
                std::memcpy(tx.data, pending, pendingLen);
                kern_return_t skr = callDriver(conn, AthControl::SendEAPOL, &tx, nullptr);
                if (skr == KERN_SUCCESS) {
                    pendingLen = 0;
                    if (keysSubmitted) m4Sent = true;
                }
            }
            if (m4Sent && !authorized && !(cur.flags & 8) && cur.phase == 3) {
                if (callDriver(conn, AthControl::Authorize, nullptr, nullptr) == KERN_SUCCESS) {
                    authorized = true;
                }
            }
        }
        if ((cur.flags & 4) && !reportedUp) {
            reportedUp = true;
            if (!daemonize) {
                std::printf("[OK] Link is UP! macOS DHCP is active. Keep open (Ctrl+C to disconnect).\n");
            }
        }
        usleep(reportedUp ? 100000 : 20000);
    }

    cmdDisconnect(conn);
    return 0;
}

static void usage(const char *prog) {
    std::printf(
        "Usage:\n"
        "  %s status                        Show driver & connection status\n"
        "  %s scan [--rescan]               Scan and list Wi-Fi networks\n"
        "  %s connect [-d] <SSID> [PASS]    Connect to WPA2 or Open Wi-Fi (-d runs in background)\n"
        "  %s disconnect                    Disconnect current Wi-Fi session\n",
        prog, prog, prog, prog);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }
    io_connect_t conn = openDriver();
    if (conn == IO_OBJECT_NULL) return 1;

    int rc = 0;
    const char *cmd = argv[1];
    if (std::strcmp(cmd, "status") == 0) {
        rc = cmdStatus(conn);
    } else if (std::strcmp(cmd, "scan") == 0) {
        bool rescan = (argc >= 3 && std::strcmp(argv[2], "--rescan") == 0);
        rc = cmdScan(conn, rescan);
    } else if (std::strcmp(cmd, "disconnect") == 0) {
        rc = cmdDisconnect(conn);
    } else if (std::strcmp(cmd, "connect") == 0) {
        int idx = 2;
        bool daemonize = false;
        if (idx < argc && (std::strcmp(argv[idx], "-d") == 0 || std::strcmp(argv[idx], "--daemon") == 0)) {
            daemonize = true;
            ++idx;
        }
        if (idx >= argc) {
            usage(argv[0]);
            rc = 1;
        } else {
            const char *ssid = argv[idx];
            const char *pass = (idx + 1 < argc) ? argv[idx + 1] : nullptr;
            rc = cmdConnect(conn, ssid, pass, daemonize);
        }
    } else {
        usage(argv[0]);
        rc = 1;
    }

    if (conn != IO_OBJECT_NULL) IOServiceClose(conn);
    return rc;
}

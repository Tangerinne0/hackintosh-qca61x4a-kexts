#!/usr/bin/env python3
r"""
OEM Adaptation, In-Kernel WPA2 AutoConnect & Recovery CLI Patch for Ath10kMac
Target Hardware:
  PCI\VEN_168C&DEV_003E&SUBSYS_084711AD&REV_32
  - Vendor ID:      0x168C (Qualcomm Atheros)
  - Device ID:      0x003E (QCA6174 / QCA61x4A 802.11ac Wireless Network Adapter)
  - Subvendor ID:   0x11AD (Lite-On Communications / QCNFA344A)
  - Subdevice ID:   0x0847
  - Revision:       0x32   (QCA6174 Rome hw3.2)

Features applied idempotently to an Ath10kMac source checkout:
  1. Verifies Info.plist PCI matching (0x003e168c) and injects QCAOEMTargetProfile + default AutoConnect keys.
  2. Verifies board-2.bin container for QCA6174 hw3.2 calibration.
  3. Installs freestanding kernel WPA2-PSK/Open AutoConnect engine (Ath10kKernelCrypto.hpp,
     Ath10kAutoConnect.hpp, Ath10kAutoConnect.cpp) so Wi-Fi works out-of-the-box in macOS Recovery / Installer!
  4. Installs headless Recovery Terminal utility (cli/ath10k-cli.cpp) and wires Makefile targets.
"""

from __future__ import annotations

import argparse
import plistlib
import shutil
import sys
from pathlib import Path

TARGET_PCI_MATCH = "0x003e168c"
ATH10K_BDIE_MAGIC = b"QCA-ATH10K-BOARD"


def find_info_plists(root: Path) -> list[Path]:
    candidates: list[Path] = []
    for p in root.rglob("Info.plist"):
        parts = {part.lower() for part in p.parts}
        if "build" in parts or ".git" in parts or "mackernelsdk" in parts:
            continue
        if "app" in parts or "connectivity" in parts:
            continue
        candidates.append(p)
    return candidates


def patch_info_plist(plist_path: Path) -> bool:
    with plist_path.open("rb") as f:
        try:
            data = plistlib.load(f)
        except Exception as exc:
            print(f"[WARN] Skipping non-XML/binary plist {plist_path}: {exc}")
            return False

    personalities = data.get("IOKitPersonalities")
    if not isinstance(personalities, dict) or not personalities:
        return False

    modified = False
    for name, pers in personalities.items():
        if not isinstance(pers, dict):
            continue
        if pers.get("IOProviderClass", "") != "IOPCIDevice":
            continue
        family = pers.get("Ath10kFamily", name)
        if "9377" in str(family) or "9377" in str(name):
            continue

        match_key = "IOPCIPrimaryMatch" if "IOPCIPrimaryMatch" in pers else "IOPCIMatch"
        current_match = str(pers.get(match_key, "")).strip()
        tokens = current_match.lower().split()
        if TARGET_PCI_MATCH not in tokens:
            tokens.insert(0, TARGET_PCI_MATCH)
            pers[match_key] = " ".join(tokens)
            modified = True
            print(f"[PATCH] Added {TARGET_PCI_MATCH} to {name}.{match_key}")
        else:
            print(f"[OK] {name}.{match_key} already matches {TARGET_PCI_MATCH} ({current_match})")

        oem_info = {
            "OEMVendor": "Lite-On / Qualcomm Atheros",
            "PCIID": "168c:003e",
            "SubsystemID": "11ad:0847",
            "HardwareRevision": "0x32 (hw3.2)",
            "TargetOS": "macOS 14 Sonoma / 15 Sequoia+",
        }
        if pers.get("QCAOEMTargetProfile") != oem_info:
            pers["QCAOEMTargetProfile"] = oem_info
            modified = True

        if "Ath10kAutoConnect" not in pers:
            pers["Ath10kAutoConnect"] = False
            modified = True

    if modified:
        with plist_path.open("wb") as f:
            plistlib.dump(data, f, sort_keys=False)
        print(f"[SAVED] Updated kext Info.plist: {plist_path}")
    return modified


def inspect_board2_bin(root: Path) -> None:
    board_files = list(root.rglob("board-2.bin"))
    if not board_files:
        print("[INFO] No board-2.bin present yet.")
        return

    needle_exact = b"subsystem-vendor=11ad,subsystem-device=0847"
    needle_vendor = b"bus=pci,bmi-chip-id=0,bmi-board-id="

    for bf in board_files:
        if "QCA9377" in bf.parts:
            continue
        blob = bf.read_bytes()
        if not blob.startswith(ATH10K_BDIE_MAGIC):
            print(f"[WARN] {bf} does not start with QCA-ATH10K-BOARD magic")
            continue
        has_exact = needle_exact in blob
        bmi_count = blob.count(needle_vendor)
        print(f"[OK] Verified QCA-ATH10K-BOARD container: {bf} ({len(blob)} bytes, {bmi_count} BMI entries, exact 11ad:0847={has_exact})")


def replace_once_idempotent(file_path: Path, marker: str, target: str, replacement: str) -> None:
    text = file_path.read_text(encoding="utf-8")
    if marker in text:
        print(f"[OK] Already patched: {file_path.name} ({marker.strip()})")
        return
    if target not in text:
        raise RuntimeError(f"Expected anchor not found in {file_path}:\n{target}")
    updated = text.replace(target, replacement, 1)
    file_path.write_text(updated, encoding="utf-8", newline="\n")
    print(f"[PATCH] Updated {file_path.name}")


def inject_autoconnect_and_cli(src_root: Path, wifi_project_dir: Path) -> None:
    custom_src = wifi_project_dir / "src"
    custom_cli = wifi_project_dir / "cli"

    kext_dir = src_root / "src" / "kext"
    cli_dir = src_root / "cli"
    cli_dir.mkdir(parents=True, exist_ok=True)

    for fname in ("Ath10kKernelCrypto.hpp", "Ath10kAutoConnect.hpp", "Ath10kAutoConnect.cpp"):
        src_file = custom_src / fname
        if not src_file.is_file():
            raise FileNotFoundError(f"Missing custom kext source file: {src_file}")
        shutil.copy2(src_file, kext_dir / fname)
        print(f"[COPY] Installed src/kext/{fname}")

    cli_file = custom_cli / "ath10k-cli.cpp"
    if cli_file.is_file():
        shutil.copy2(cli_file, cli_dir / "ath10k-cli.cpp")
        print("[COPY] Installed cli/ath10k-cli.cpp")

    # 1. Patch src/kext/Ath10kPCIDevice.hpp
    pci_hpp = kext_dir / "Ath10kPCIDevice.hpp"
    replace_once_idempotent(
        pci_hpp,
        '#include "Ath10kAutoConnect.hpp"',
        '#include "../shared/Ath10kControl.hpp"',
        '#include "../shared/Ath10kControl.hpp"\n#include "Ath10kAutoConnect.hpp"',
    )
    replace_once_idempotent(
        pci_hpp,
        "Ath10k::AutoConnectState _autoConnect{};",
        "    IOUserClient *_controlOwner=nullptr;",
        "    IOUserClient *_controlOwner=nullptr;\n"
        "    Ath10k::AutoConnectState _autoConnect{};\n"
        "    void initAutoConnectConfig();\n"
        "    const char *serviceAutoConnect(UInt64 nowMs);\n"
        "    void publishAutoConnectProperties();",
    )

    # 2. Patch src/kext/Ath10kNetwork.cpp
    net_cpp = kext_dir / "Ath10kNetwork.cpp"
    replace_once_idempotent(
        net_cpp,
        "initAutoConnectConfig();",
        "    return attachInterface(&_networkInterface);",
        "    initAutoConnectConfig();\n    return attachInterface(&_networkInterface);",
    )

    # 3. Patch src/kext/Ath10kPCIDevice.cpp
    pci_cpp = kext_dir / "Ath10kPCIDevice.cpp"
    text = pci_cpp.read_text(encoding="utf-8")
    if "_autoConnect.wipeAll();" not in text:
        anchor = "    releaseWMIRuntime();\n    Ath10k::wipeConnectionSecrets(_connection);"
        repl = "    releaseWMIRuntime();\n    Ath10k::wipeConnectionSecrets(_connection);\n    _autoConnect.wipeAll();"
        if anchor not in text:
            raise RuntimeError("Could not find stop()/free() cleanup anchor in Ath10kPCIDevice.cpp")
        text = text.replace(anchor, repl)
        pci_cpp.write_text(text, encoding="utf-8", newline="\n")
        print("[PATCH] Added _autoConnect.wipeAll() to Ath10kPCIDevice::stop/free")

    replace_once_idempotent(
        pci_cpp,
        "serviceAutoConnect(",
        "    if (!error) error=serviceDataTX(Ath10k::uptimeNS()/1000000u);",
        "    if (!error) error=serviceDataTX(Ath10k::uptimeNS()/1000000u);\n"
        "    if (!error) error=serviceAutoConnect(Ath10k::uptimeNS()/1000000u);",
    )
    replace_once_idempotent(
        pci_cpp,
        "_autoConnect.resetSession();",
        "    const bool resetOK=quiesceTargetAfterBMI();\n    Ath10k::wipeConnectionSecrets(_connection);",
        "    const bool resetOK=quiesceTargetAfterBMI();\n    Ath10k::wipeConnectionSecrets(_connection);\n    _autoConnect.resetSession();",
    )

    # 4. Patch src/kext/Ath10kUserClient.cpp so user-space App / CLI can cleanly disconnect or override AutoConnect
    uc_cpp = kext_dir / "Ath10kUserClient.cpp"
    replace_once_idempotent(
        uc_cpp,
        "_autoConnect.pausedByUser=true;",
        '  self->_controlOwner=static_cast<IOUserClient *>(who);s.error="none";s.stage=Ath10k::LinkStage::Scan;',
        '  self->_autoConnect.pausedByUser=true;self->_autoConnect.resetSession();self->publishAutoConnectProperties();\n'
        '  self->_controlOwner=static_cast<IOUserClient *>(who);s.error="none";s.stage=Ath10k::LinkStage::Scan;',
    )
    replace_once_idempotent(
        uc_cpp,
        "paused-by-user-disconnect",
        " if(self->_controlOwner!=who)return kIOReturnNotPermitted;",
        ' if((r.operation==Cancel || r.operation==Disconnect) && !self->_controlOwner && self->_autoConnect.activeSession){\n'
        '  self->_autoConnect.pausedByUser=true;self->_autoConnect.resetSession();\n'
        '  self->_autoConnect.status="paused-by-user-disconnect";self->publishAutoConnectProperties();\n'
        ' }else if(self->_controlOwner!=who)return kIOReturnNotPermitted;',
    )

    # 5. Patch Makefile to compile Ath10kAutoConnect.o and build ath10k-cli
    makefile = src_root / "Makefile"
    replace_once_idempotent(
        makefile,
        "Ath10kAutoConnect.o",
        "OBJS := $(BUILD_DIR)/Ath10kUserClient.o $(BUILD_DIR)/Ath10kNetwork.o $(BUILD_DIR)/Ath10kRuntime.o $(BUILD_DIR)/Ath10kPower.o $(BUILD_DIR)/Ath10kPCIDevice.o $(BUILD_DIR)/kmod_info.o",
        "OBJS := $(BUILD_DIR)/Ath10kUserClient.o $(BUILD_DIR)/Ath10kNetwork.o $(BUILD_DIR)/Ath10kRuntime.o $(BUILD_DIR)/Ath10kPower.o $(BUILD_DIR)/Ath10kAutoConnect.o $(BUILD_DIR)/Ath10kPCIDevice.o $(BUILD_DIR)/kmod_info.o",
    )
    replace_once_idempotent(
        makefile,
        "src/kext/Ath10kAutoConnect.cpp",
        "$(BUILD_DIR)/Ath10kUserClient.o: src/kext/Ath10kUserClient.cpp $(wildcard src/kext/*.hpp src/shared/*.hpp) | $(BUILD_DIR)\n\t$(CXX) $(CXXFLAGS) -c $< -o $@",
        "$(BUILD_DIR)/Ath10kUserClient.o: src/kext/Ath10kUserClient.cpp $(wildcard src/kext/*.hpp src/shared/*.hpp) | $(BUILD_DIR)\n\t$(CXX) $(CXXFLAGS) -c $< -o $@\n\n"
        "$(BUILD_DIR)/Ath10kAutoConnect.o: src/kext/Ath10kAutoConnect.cpp $(wildcard src/kext/*.hpp src/shared/*.hpp) | $(BUILD_DIR)\n\t$(CXX) $(CXXFLAGS) -c $< -o $@",
    )
    replace_once_idempotent(
        makefile,
        "Ath10kAutoConnect.hpp",
        "$(BUILD_DIR)/Ath10kPCIDevice.o: src/kext/Ath10kRxBuffers.hpp",
        "$(BUILD_DIR)/Ath10kPCIDevice.o: src/kext/Ath10kRxBuffers.hpp src/kext/Ath10kAutoConnect.hpp src/kext/Ath10kKernelCrypto.hpp",
    )
    replace_once_idempotent(
        makefile,
        ".PHONY: cli",
        ".PHONY: app\napp:\n\t./scripts/build-connectivity.sh",
        ".PHONY: app\napp:\n\t./scripts/build-connectivity.sh\n\n"
        ".PHONY: cli\ncli: | $(BUILD_DIR)\n"
        "\t@mkdir -p \"$(OUT_DIR)\"\n"
        "\t$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations $(ARCH) $(MINOS) cli/ath10k-cli.cpp -framework IOKit -framework Security -o \"$(OUT_DIR)/ath10k-cli\"\n"
        "\tcodesign --force --sign - \"$(OUT_DIR)/ath10k-cli\"\n",
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Adapt Ath10kMac for QCA61x4A + In-Kernel WPA2 AutoConnect & Recovery CLI")
    parser.add_argument("source_dir", type=Path, help="Path to cloned Ath10kMac repository")
    args = parser.parse_args()

    src = args.source_dir.resolve()
    if not src.exists():
        print(f"[ERROR] Ath10kMac directory does not exist: {src}", file=sys.stderr)
        return 1

    wifi_project_dir = Path(__file__).resolve().parents[1]

    plists = find_info_plists(src)
    for plist in plists:
        patch_info_plist(plist)

    inspect_board2_bin(src)
    inject_autoconnect_and_cli(src, wifi_project_dir)
    print("[DONE] Ath10kMac adaptation + In-Kernel WPA2 AutoConnect + Recovery CLI applied cleanly.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

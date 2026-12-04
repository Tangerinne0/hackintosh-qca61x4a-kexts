#!/usr/bin/env python3
"""
Configure in-kernel Wi-Fi AutoConnect (WPA2-PSK or Open) directly inside
Ath10kMac.kext/Contents/Info.plist WITHOUT recompiling the kext!

Works on Windows, macOS, and Linux using only the Python 3 standard library.
Precomputes the 32-byte WPA2 Pairwise Master Key (PMK) via PBKDF2-HMAC-SHA1
so your plaintext Wi-Fi password does not need to be stored in Info.plist,
and the kext connects automatically inside macOS Recovery / Installer!

Examples:
  # Configure WPA2-Personal Wi-Fi on an OpenCore USB drive (Windows/macOS/Linux):
  python configure_wifi_autoconnect.py --kext "F:\\EFI\\OC\\Kexts\\Ath10kMac.kext" --ssid "MyHomeWiFi" --password "MySecretPassword"

  # Configure an Open (unencrypted) Wi-Fi hotspot:
  python configure_wifi_autoconnect.py --kext "F:\\EFI\\OC\\Kexts\\Ath10kMac.kext" --ssid "iPhoneHotspot" --open

  # Disable AutoConnect and wipe saved SSID/PMK from Info.plist:
  python configure_wifi_autoconnect.py --kext "F:\\EFI\\OC\\Kexts\\Ath10kMac.kext" --disable
"""

from __future__ import annotations

import argparse
import hashlib
import plistlib
import re
import sys
from pathlib import Path


def resolve_plist_path(target: Path) -> Path:
    if target.name.lower() == "info.plist" and target.is_file():
        return target
    candidate = target / "Contents" / "Info.plist"
    if candidate.is_file():
        return candidate
    raise FileNotFoundError(f"Could not find Info.plist at {target} or {candidate}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Configure Ath10kMac.kext in-kernel Wi-Fi AutoConnect for macOS Recovery & Desktop")
    parser.add_argument("--kext", required=True, type=Path, help="Path to Ath10kMac.kext (or its Contents/Info.plist)")
    parser.add_argument("--ssid", type=str, help="Wi-Fi network name (SSID, 1..32 UTF-8 bytes)")
    parser.add_argument("--password", type=str, help="WPA2-Personal passphrase (8..63 UTF-8 bytes)")
    parser.add_argument("--open", action="store_true", help="Connect to an open (passwordless) Wi-Fi network")
    parser.add_argument("--bssid", type=str, help="Optional AP MAC address lock (e.g. aa:bb:cc:dd:ee:ff)")
    parser.add_argument("--hidden", action="store_true", help="Allow hidden SSID (requires --bssid)")
    parser.add_argument("--store-plaintext", action="store_true", help="Store plaintext password instead of precomputed 32-byte PMK")
    parser.add_argument("--disable", action="store_true", help="Disable AutoConnect and remove saved credentials from Info.plist")
    args = parser.parse_args()

    try:
        plist_path = resolve_plist_path(args.kext)
    except FileNotFoundError as exc:
        print(f"[ERROR] {exc}", file=sys.stderr)
        return 1

    with plist_path.open("rb") as f:
        data = plistlib.load(f)

    personalities = data.get("IOKitPersonalities", {})
    if not isinstance(personalities, dict) or not personalities:
        print(f"[ERROR] No IOKitPersonalities in {plist_path}", file=sys.stderr)
        return 1

    auto_keys = (
        "Ath10kAutoConnect",
        "Ath10kAutoSSID",
        "Ath10kAutoPMK",
        "Ath10kAutoPassword",
        "Ath10kConnectPassword",
        "Ath10kAutoOpen",
        "Ath10kAutoBSSID",
        "Ath10kAutoHidden",
    )

    if args.disable:
        for pers in personalities.values():
            if isinstance(pers, dict):
                for k in auto_keys:
                    pers.pop(k, None)
                pers["Ath10kAutoConnect"] = False
        with plist_path.open("wb") as f:
            plistlib.dump(data, f, sort_keys=False)
        print(f"[OK] Disabled AutoConnect and wiped saved Wi-Fi credentials in {plist_path}")
        return 0

    if not args.ssid:
        print("[ERROR] --ssid is required (unless --disable is used).", file=sys.stderr)
        return 1

    ssid_bytes = args.ssid.encode("utf-8")
    if not (1 <= len(ssid_bytes) <= 32):
        print("[ERROR] SSID must be between 1 and 32 UTF-8 bytes.", file=sys.stderr)
        return 1

    if args.open and args.password:
        print("[ERROR] Specify either --password (WPA2) or --open, not both.", file=sys.stderr)
        return 1
    if not args.open and not args.password:
        print("[ERROR] Specify --password <WPA2_PASS> or --open.", file=sys.stderr)
        return 1

    bssid_bytes: bytes | None = None
    if args.bssid:
        if not re.fullmatch(r"(?:[0-9a-fA-F]{2}[:-]){5}[0-9a-fA-F]{2}", args.bssid):
            print("[ERROR] --bssid must be in format aa:bb:cc:dd:ee:ff", file=sys.stderr)
            return 1
        bssid_bytes = bytes.fromhex(re.sub(r"[:-]", "", args.bssid))
        if not any(bssid_bytes) or (bssid_bytes[0] & 1):
            print("[ERROR] --bssid must be a non-zero unicast MAC address.", file=sys.stderr)
            return 1

    if args.hidden and not bssid_bytes:
        print("[ERROR] --hidden requires --bssid.", file=sys.stderr)
        return 1

    pmk: bytes | None = None
    if args.password:
        pass_bytes = args.password.encode("utf-8")
        if not (8 <= len(pass_bytes) <= 63):
            print("[ERROR] WPA2 passphrase must be between 8 and 63 UTF-8 bytes.", file=sys.stderr)
            return 1
        pmk = hashlib.pbkdf2_hmac("sha1", pass_bytes, ssid_bytes, 4096, 32)

    updated = 0
    for name, pers in personalities.items():
        if not isinstance(pers, dict) or pers.get("IOProviderClass") != "IOPCIDevice":
            continue
        for k in auto_keys:
            pers.pop(k, None)
        pers["Ath10kAutoConnect"] = True
        pers["Ath10kAutoSSID"] = args.ssid
        if args.open:
            pers["Ath10kAutoOpen"] = True
        elif args.store_plaintext:
            pers["Ath10kAutoPassword"] = args.password
        else:
            assert pmk is not None
            pers["Ath10kAutoPMK"] = pmk
        if bssid_bytes:
            pers["Ath10kAutoBSSID"] = bssid_bytes
        if args.hidden:
            pers["Ath10kAutoHidden"] = True
        updated += 1

    with plist_path.open("wb") as f:
        plistlib.dump(data, f, sort_keys=False)

    mode = "OPEN" if args.open else ("WPA2-PSK (plaintext)" if args.store_plaintext else "WPA2-PSK (32-byte PBKDF2 PMK)")
    print(f"[OK] Configured AutoConnect for SSID '{args.ssid}' [{mode}] across {updated} PCI personalities in:")
    print(f"     {plist_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

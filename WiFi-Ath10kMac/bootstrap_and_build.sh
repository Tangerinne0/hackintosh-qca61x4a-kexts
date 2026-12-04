#!/usr/bin/env bash
set -euo pipefail

# Bootstrap & Build script for Ath10kMac Wi-Fi kext + In-Kernel WPA2 AutoConnect + Recovery CLI
# Runs on macOS (local Xcode or GitHub Actions macos-latest)

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK_DIR="${SCRIPT_DIR}/upstream"
OUT_DIR="${SCRIPT_DIR}/dist"

ATH10KMAC_REPO="${ATH10KMAC_REPO:-https://github.com/jonasw8/Ath10kMac.git}"
MACKERNELSDK_REPO="${MACKERNELSDK_REPO:-https://github.com/acidanthera/MacKernelSDK.git}"

echo "==> Preparing workspace in ${WORK_DIR}"
mkdir -p "${WORK_DIR}" "${OUT_DIR}"

if [ ! -d "${WORK_DIR}/Ath10kMac/.git" ]; then
    echo "==> Cloning Ath10kMac from ${ATH10KMAC_REPO}"
    git clone --depth 1 "${ATH10KMAC_REPO}" "${WORK_DIR}/Ath10kMac"
else
    echo "==> Using existing Ath10kMac checkout"
fi

if [ ! -d "${WORK_DIR}/Ath10kMac/MacKernelSDK/Headers" ]; then
    echo "==> Cloning Acidanthera MacKernelSDK"
    rm -rf "${WORK_DIR}/Ath10kMac/MacKernelSDK"
    git clone --depth 1 "${MACKERNELSDK_REPO}" "${WORK_DIR}/Ath10kMac/MacKernelSDK"
fi

echo "==> Applying QCA61x4A OEM adaptation + In-Kernel WPA2 AutoConnect + Recovery CLI"
python3 "${SCRIPT_DIR}/patches/apply_qca6174_liteon_084711ad.py" "${WORK_DIR}/Ath10kMac"

echo "==> Building Ath10kMac.kext"
pushd "${WORK_DIR}/Ath10kMac" >/dev/null
make clean || true
make prepare-firmware
make kext

KEXT_PATH=""
if [ -d "build/out/Ath10kMac.kext" ]; then
    KEXT_PATH="build/out/Ath10kMac.kext"
else
    KEXT_PATH="$(find build -maxdepth 3 -name 'Ath10kMac.kext' -type d | head -n 1)"
fi

if [ -z "${KEXT_PATH}" ] || [ ! -d "${KEXT_PATH}" ]; then
    echo "[ERROR] Ath10kMac.kext was not produced!" >&2
    exit 1
fi

rm -rf "${OUT_DIR}/Ath10kMac.kext"
cp -R "${KEXT_PATH}" "${OUT_DIR}/Ath10kMac.kext"

echo "==> Validating Ath10kMac.kext bundle"
plutil -lint "${OUT_DIR}/Ath10kMac.kext/Contents/Info.plist"
file "${OUT_DIR}/Ath10kMac.kext/Contents/MacOS/"*

if grep -qE '^app:' Makefile 2>/dev/null; then
    echo "==> Building companion GUI app (Ath10k Connectivity.app)"
    make app || echo "[WARN] Companion app Make target returned non-zero; continuing."
fi

if grep -qE '^cli:' Makefile 2>/dev/null; then
    echo "==> Building headless Recovery Terminal utility (ath10k-cli)"
    make cli
fi

APP_FOUND="$(find build -maxdepth 4 -name '*.app' -type d 2>/dev/null | head -n 1 || true)"
if [ -n "${APP_FOUND}" ] && [ -d "${APP_FOUND}" ]; then
    rm -rf "${OUT_DIR}/$(basename "${APP_FOUND}")"
    cp -R "${APP_FOUND}" "${OUT_DIR}/"
    echo "==> Copied companion app: $(basename "${APP_FOUND}")"
fi

if [ -f "build/out/ath10k-cli" ]; then
    cp "build/out/ath10k-cli" "${OUT_DIR}/ath10k-cli"
    chmod +x "${OUT_DIR}/ath10k-cli"
    echo "==> Copied Recovery CLI utility: ath10k-cli"
fi

cp "${SCRIPT_DIR}/configure_wifi_autoconnect.py" "${OUT_DIR}/configure_wifi_autoconnect.py"

popd >/dev/null
echo "==> Done! Output artifacts in ${OUT_DIR}"

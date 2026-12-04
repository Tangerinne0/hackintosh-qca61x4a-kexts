# Wi-Fi Kext (`Ath10kMac` + In-Kernel WPA2 AutoConnect & Recovery CLI)

## Целевое оборудование
- **Модель:** Qualcomm Atheros QCA61x4A / QCA6174A (модуль Lite-On QCNFA344A)
- **Windows PnP ID:** `PCI\VEN_168C&DEV_003E&SUBSYS_084711AD&REV_32`
- **PCI ID:** `168c:003e` (`Subsystem 11ad:0847`, `rev 0x32` / Rome hw3.2)
- **Целевая ОС:** macOS Sonoma 14 / Sequoia 15+ (включая среду установки **macOS Recovery**)

## Что добавлено поверх апстрима `jonasw8/Ath10kMac`
1. **`src/Ath10kKernelCrypto.hpp`** — полностью автономная (freestanding C++17) ядерная криптография для WPA2:
   - `SHA-1`, `HMAC-SHA1`, `PBKDF2-HMAC-SHA1` (4096 итераций с предвычислением midstate), `AES-128-ECB` decrypt для RFC 3394 Key Unwrap.
   - Кадр стека каждой функции `< 1 КБ` (проходит проверку `-Wframe-larger-than=4096 -Werror=frame-larger-than`) и использует только публичные KPI ядра XNU.
2. **`src/Ath10kAutoConnect.{hpp,cpp}`** — ядерный автоконнект WPA2-PSK и открытых сетей:
   - Настраивается без перекомпиляции через `Info.plist` (`configure_wifi_autoconnect.py`), `DeviceProperties` или `boot-args` (`ath10k_ssid=... ath10k_psk=...`).
   - Автоматически сканирует эфир, выбирает точку доступа с лучшим SNR, проходит 4-way handshake M1–M4, поддерживает групповой и парный рекеинг (`GTK`/`PTK`) и поднимает `IONetworkInterface` (`en0`) под DHCP прямо в установщике macOS.
   - При ручном подключении или отключении через `Ath10k Connectivity.app` или `ath10k-cli` аккуратно уступает управление пользовательскому клиенту.
3. **`cli/ath10k-cli.cpp`** — легковесная консольная утилита без зависимостей от Cocoa/AppKit (`IOKit` + `Security`), работающая прямо в Терминале **macOS Recovery** (`scan`, `connect -d`, `status`, `disconnect`).
4. **`configure_wifi_autoconnect.py`** — кроссплатформенный Python-скрипт для записи `SSID` и 32-байтового `PMK` в `Ath10kMac.kext/Contents/Info.plist`.

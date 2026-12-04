# Hackintosh Kext Suite: Qualcomm Atheros QCA61x4A (`168C:003E` + `04CA:301F`)

Полный комплект исходного кода, патчей и облачной автосборки драйверов (`.kext`) под **macOS Sonoma 14 / Sequoia 15+** для комбинированного модуля **Qualcomm Atheros QCA61x4A (QCA6174A / Lite-On QCNFA344A)** — включая **работу Wi-Fi прямо в установщике macOS Recovery**!

| Модуль | Идентификатор устройства (Windows PnP) | Целевой драйвер (`.kext`) | Архитектура |
| :--- | :--- | :--- | :--- |
| **Wi-Fi 802.11ac** | `PCI\VEN_168C&DEV_003E&SUBSYS_084711AD&REV_32` | `Ath10kMac.kext` (+ **ядерный WPA2 AutoConnect**, `ath10k-cli` и `Ath10k Connectivity.app`) | Порт Linux `ath10k` поверх `IOPCIDevice` / `IOEthernetController` с встроенным в ядро WPA2-PSK суппликантом (работает в macOS Recovery без GUI!) |
| **Bluetooth 4.2** | `USB\VID_04CA&PID_301F` | `QCABluetoothFirmware.kext` + `BlueToolFixup.kext` | Написанный с нуля на C++17 / IOKit загрузчик прошивки QCA Rome 3.2 (`rampatch_usb_00000302.bin` + `nvm_usb_00000302.bin`) поверх `IOUSBHostDevice` |

---

## Как работает Wi-Fi в установщике macOS (Recovery) и до входа в систему

В базовом `Ath10kMac` подключение к WPA2 требовало запущенного GUI-приложения на рабочем столе. В этой сборке добавлены **3 способа** поднять Wi-Fi прямо в **macOS Recovery / Online Installer** (без пересборки `.kext`!):

### Способ 1 (Рекомендуемый): Скрипт `configure_wifi_autoconnect.py` (Windows / macOS / Linux)
Прямо на флешке с OpenCore выполните:
```bash
python WiFi-Ath10kMac/configure_wifi_autoconnect.py \
  --kext "F:/EFI/OC/Kexts/Ath10kMac.kext" \
  --ssid "ИмяВашегоWiFi" \
  --password "ПарольОтWiFi"
```
* Скрипт сам вычисляет 32-байтовый ключ `PMK` (`PBKDF2-HMAC-SHA1`, 4096 итераций) и прописывает его в `Info.plist` (открытый пароль в файле хранить не нужно!).
* При загрузке установщика macOS драйвер автоматически сканирует эфир, выбирает лучшую точку доступа (5 ГГц / 2.4 ГГц), проходит 4-way handshake WPA2-AES прямо в ядре (включая ротацию ключей GTK/PTK при долгом скачивании macOS) и поднимает интерфейс как активный `Ethernet` с DHCP.

### Способ 2: Через `boot-args` в `EFI/OC/config.plist`
Можно вообще не трогать `Ath10kMac.kext`, а просто добавить в `NVRAM -> Add -> 7C436110-AB2A-4BBB-A880-FE41995C9F82 -> boot-args`:
```text
ath10k_ssid=MyHomeWiFi ath10k_psk=MySecretPassword
```
*(Пробелы в имени сети или пароле кодируются как `%20`, например `ath10k_ssid=My%20WiFi`. Для отключения автоконнекта на один запуск используйте флаг `-ath10knoauto`.)*

### Способ 3: Интерактивно из Терминала в macOS Recovery (`ath10k-cli`)
Положите бинарник `Tools/ath10k-cli` из архива сборки на установочную флешку. В установщике macOS откройте **Утилиты → Терминал**:
```bash
/Volumes/Install\ macOS\ Sequoia/ath10k-cli scan
/Volumes/Install\ macOS\ Sequoia/ath10k-cli connect -d "MyHomeWiFi" "MySecretPassword"
/Volumes/Install\ macOS\ Sequoia/ath10k-cli status
```
Флаг `-d` уводит суппликант в фон — можно закрывать Терминал и запускать установку macOS по сети!

---

## Структура проекта

- `Bluetooth-QCA/` — написанный с нуля драйвер ядра **`QCABluetoothFirmware.kext`**:
  - `QCABluetoothFirmware/QCABluetoothFirmware.{hpp,cpp}` — жизненный цикл `IOService`, захват `IOUSBHostDevice`, защита от повторного `probe()` через `FirmwareLoaded` и передача контроллера в `BlueToolFixup` / `bluetoothd` под именем `"Bluetooth USB Host Controller"`.
  - `QCABluetoothFirmware/QCARomeUSBController.{hpp,cpp}` — реализация протокола QCA Rome USB DFU (`QCA_GET_TARGET_VERSION = 0x09`, `QCA_CHECK_STATUS = 0x05`, `QCA_DFU_DOWNLOAD = 0x01` по EP0 + пакетная передача по 4096 байт через Bulk-OUT EP2).
  - `scripts/embed_qca_firmware.py` — скачивание прошивок из `linux-firmware` и генерация `GeneratedFirmwareData.inc`.
- `WiFi-Ath10kMac/` — адаптация и расширение **`Ath10kMac.kext`** под `168C:003E` (`SUBSYS 11AD:0847`, `REV 0x32`):
  - `src/Ath10kKernelCrypto.hpp` — автономная ядерная реализация `SHA-1`, `HMAC-SHA1`, `PBKDF2-HMAC-SHA1` и `AES-128-ECB` без внешних зависимостей и с кадром стека `< 1 КБ`.
  - `src/Ath10kAutoConnect.{hpp,cpp}` — ядерная стейт-машина автопоиска сети, WPA2 4-way handshake, ротации GTK/PTK и бесшовной передачи управления GUI-клиенту на рабочем столе.
  - `cli/ath10k-cli.cpp` — консольная утилита без зависимостей от Cocoa/AppKit специально для macOS Recovery.
  - `configure_wifi_autoconnect.py` — скрипт записи SSID / PMK в `Ath10kMac.kext/Contents/Info.plist` без перекомпиляции.
  - `patches/apply_qca6174_liteon_084711ad.py` — автоматическая инъекция патчей и OEM-профиля.
- `OpenCore/config-qca61x4a-snippet.plist` — готовый блок `Kernel -> Add` и `NVRAM` для `EFI/OC/config.plist`.
- `.github/workflows/build-hackintosh-kexts.yml` — пайплайн GitHub Actions (`macos-latest`), собирающий единый архив **`Hackintosh-QCA61x4A-OpenCore-Bundle.zip`**.

---

## Содержимое готового артефакта `Hackintosh-QCA61x4A-OpenCore-Bundle.zip`

После прогона GitHub Actions скачайте артефакт **`Hackintosh-QCA61x4A-OpenCore-Bundle`**:
- `EFI/OC/Kexts/Lilu.kext`
- `EFI/OC/Kexts/BlueToolFixup.kext`
- `EFI/OC/Kexts/QCABluetoothFirmware.kext`
- `EFI/OC/Kexts/Ath10kMac.kext` *(с поддержкой WPA2 AutoConnect в Recovery)*
- `Tools/ath10k-cli` *(консольный Wi-Fi клиент для Терминала macOS Recovery)*
- `Tools/configure_wifi_autoconnect.py` *(скрипт настройки Wi-Fi в `Info.plist`)*
- `Apps/Ath10k Connectivity.app` *(GUI-приложение для рабочего стола macOS)*
- `Debug/QCABluetoothFirmware.kext`

---

## Установка в OpenCore (macOS Sonoma 14 / Sequoia 15+)

1. **USB-маппинг (обязательно для Bluetooth):**
   Убедитесь, что внутренний USB-порт модуля `USB\VID_04CA&PID_301F` размечен в `UTBMap.kext` / `USBPorts.kext` с типом **`255` (Internal)**.
2. **Копирование kext'ов:**
   Скопируйте `Lilu.kext`, `BlueToolFixup.kext`, `QCABluetoothFirmware.kext` и `Ath10kMac.kext` в `EFI/OC/Kexts/`.
3. **Настройка Wi-Fi для установщика (по желанию):**
   Запустите `configure_wifi_autoconnect.py` на `EFI/OC/Kexts/Ath10kMac.kext` или пропишите `ath10k_ssid=... ath10k_psk=...` в `boot-args`.
4. **Порядок загрузки в `Kernel -> Add`:**
   1. `Lilu.kext`
   2. `BlueToolFixup.kext`
   3. `QCABluetoothFirmware.kext`
   4. `Ath10kMac.kext`
5. **Холодный старт (Cold Boot) и Reset NVRAM:**
   При первом переходе из Windows в macOS полностью выключите ноутбук на 10 секунд, включите и выберите **Reset NVRAM** в меню OpenCore.

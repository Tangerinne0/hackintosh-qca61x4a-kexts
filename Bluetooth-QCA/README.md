# `QCABluetoothFirmware.kext` — Драйвер загрузки прошивки QCA Rome USB Bluetooth (`04CA:301F`)

## Целевое оборудование
- **Модель:** Qualcomm Atheros QCA61x4A / QCA6174A Bluetooth 4.2 USB Module (Lite-On)
- **Windows PnP ID:** `USB\VID_04CA&PID_301F` (`VID=1226`, `PID=12319`)
- **Архитектура чипа:** QCA Rome 3.2 (`rom_version = 0x00000302`)
- **Дополнительно поддерживаемые QCA Rome ID:** `04CA:3011`, `04CA:3015`, `04CA:3016`, `04CA:301A`, `04CA:301D`, `0CF3:E007`, `0CF3:E009`, `13D3:3496`
- **Целевая ОС:** macOS Sonoma 14 / Sequoia 15+ (также совместим с Monterey 12 / Ventura 13 через `BlueToolFixup.kext`)

## Как работает `QCABluetoothFirmware.kext`
1. **Перехват `IOUSBHostDevice` (`IOProbeScore = 3000`):** драйвер открывает USB-контроллер до пользовательского демона `bluetoothd`.
2. **Опрос ревизии ПЗУ (`QCA_GET_TARGET_VERSION = 0x09`):** считывает 20-байтную структуру `QCAVersion` через vendor-запрос `0xC0` на EP0 и определяет `rom_version` (`0x00000302` для QCA61x4A rev 3.2).
3. **Проверка статуса (`QCA_CHECK_STATUS = 0x05`):** проверяет биты `QCA_PATCH_UPDATED (0x80)` и `QCA_SYSCFG_UPDATED (0x40)`. При тёплой перезагрузке не перезаливает уже активный патч повторно, предотвращая зависание контроллера.
4. **Двухфазная DFU-загрузка (`rampatch_usb_00000302.bin` + `nvm_usb_00000302.bin`):**
   - Заголовок (`28` байт для Rampatch, `4` байта для NVM) отправляется через `QCA_DFU_DOWNLOAD (0x01)` по управляющему каналу EP0 (`0x40`).
   - Выдерживается аппаратная пауза `20 мс` для переключения Endpoint `0x02` из режима ACL в режим DFU.
   - Тело прошивки передаётся блоками по `4096` байт через `IOUSBHostPipe::io()` на Bulk-OUT Endpoint `0x02`.
5. **Передача управления нативному стеку macOS Sonoma / Sequoia:**
   - Публикует свойство `FirmwareLoaded = true` (чтобы `probe()` не захватывал устройство повторно).
   - На Darwin 21+ (Monterey, Ventura, Sonoma, Sequoia) переименовывает USB-узел в `"Bluetooth USB Host Controller"`.
   - Активирует USB-интерфейсы (`setConfiguration(1, true)`) и освобождает эксклюзивный замок `close(this)`, передавая контроллер в `BlueToolFixup.kext` + системный демон `bluetoothd`.

## Аргументы загрузки OpenCore (`boot-args`)
- `-qcabtdbg` — подробное логирование всех USB DFU пакетов и версий прошивки в лог ядра.
- `-qcabtforce` — принудительная перезаливка Rampatch + NVM даже если контроллер сообщает, что прошивка уже загружена.
- `-qcabtoff` — полное отключение драйвера (безопасный режим для отладки).

## Проверка работы в macOS
```bash
log show --last boot --predicate 'process == "kernel" AND eventMessage CONTAINS "QCABluetoothFirmware"'
ioreg -p IOUSB -l -w 0 | grep -A 20 -E "Bluetooth USB Host Controller|04ca"
```

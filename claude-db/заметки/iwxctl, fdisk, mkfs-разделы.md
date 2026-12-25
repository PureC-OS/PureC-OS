---
тип: заметка
тема: система
статус: готово
обновлено: 2026-11-15
суть: 'консольные Wi-Fi/GPT утилиты, SYS_DISK_IO 414; fdisk проверен на хосте, в ВМ нет'
раньше: project_cli_tools
---
# iwxctl, fdisk, mkfs-разделы

2026-11-15 сделано по просьбе пользователя (вместо графических Device Manager/Disks):
- src/programs/utils/iwxctl — поверх pc_wifi_* (SYS 260-264); команды как iwctl, интерактив [iwx]#; WPA2 в драйвере iwx НЕ реализован (ошибка -20), открытые сети работают.
- src/programs/utils/fdisk — интерактивный GPT (g n d t l p w q m), fdisk -l; сохраняет 446 байт загрузочного кода MBR; хост-тест: stub pc_disk_io на файл-образ, проверка sfdisk --verify — ОК.
- mkfs ext2 sdbN — раздел по номеру GPT (ext2_format_partition в src/fs/ext2/format.c, разбор имени в vfs_format_device_ex).
- SYS_DISK_IO 414 (struct disk_io_request в syscall.h), root или STORAGE_ADMIN; только ATA/AHCI (block_device_raw_run), не USB.
- syscall.c: privileged(cap) = uid0 || cap; применено к форматированию и Wi-Fi scan/connect/disconnect.
- Исправлен баг: старый mkfs не возвращал выбранный блочный диск после форматирования (корень читался с чужого диска); формат корня запрещён (-12).

**How to apply:** ядро не перечитывает GPT на лету — после fdisk нужна перезагрузка. Связано: [[Wi-Fi AX201 через iwx]], [[Фокус на ядре]].

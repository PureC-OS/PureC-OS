---
тип: заметка
тема: дистрибутив
статус: в работе
обновлено: 2027-01-02
суть: 'Разметка, своп и установка целиком в программе installer. Стенд на хосте прошёл, в ВМ не запускался. Потом удалить src/kernel/install'
---
# Установщик в userspace

Просьба пользователя 2027-01-02: в Disk configuration выбор диска, разделов, GPT, UEFI, ext2, включение и отключение свопа. Заодно его же идея вынести установку из ядра.

## Устройство
- `programs/PureC-OS-Core-Programs/installer/`: `ui.c` (меню), `disk.c` (план разметки, ничего не пишет), `target.c` (разметка и установка), `main.c` (остальные пункты).
- `utils/lib/gpt.c`: общая библиотека GPT.
- Порядок в `target.c`: снять монтирование и своп с диска, записать GPT, записать `/kernel/esp.img` в раздел EFI и сверить, `mkswap`, форматировать корень, смонтировать в `/tmp/purec-install`, скопировать по `/manifest.txt`, учётки, `fstab`, смонтировать EFI в `boot`, `mkinitcpio` с `PKG_ROOT`, пакеты через `pkg --root`.
- Имена дисков в ядре с полным путём: `/dev/sda`, а не `sda`.

## Проверка
- Стенд `~/.cache/purec-stand/installer`: `build.sh`, `drive.py auto|manual` (настоящий установщик через псевдотерминал, диск в файле, разметку судит `sfdisk`), `fuzz` (случайные правки разметки).
- ISO ядра вместе с `installer`, `memtest`, `memhog`: `~/.cache/purec-stand/installer/installer-test.iso`. Добавляются в `stage` руками, потом `make -o stage -o kernel -o programs iso`.
- **В ВМ не запускался.**

## Осталось
- ВМ: автоматическая раскладка, загрузка с диска, своп разделом и файлом, ручная раскладка рядом с чужим разделом, ноутбук не трогать.
- После этого удалить из ядра `src/kernel/install`, вызовы `install_*`, `uapi/kernel/install.h` (типы `install_user` перенести в программу), `vfs_install_device`.
- Дистрибутив с новым ядром и установщиком собран 2027-01-02: `PureC-OS-Test-DIST/out/purec-new.iso` (`ISO_NAME=purec-new ./build.sh`). Старый `purec-test-dist.iso` от 17 декабря, в нём ядро 2.2.0.
- curl 8.24 переименовал `HAVE_POSIX_STRERROR_R` в `HAVE_STRERROR_R_POSIX`, поправлено в `mk/curl/curl_config.h` Test-DIST, не закоммичено.
- Не умеет: ставить загрузчик в чужой раздел EFI (нет записи в NVRAM, пришлось бы затереть `EFI/BOOT/BOOTX64.EFI`), загрузку через BIOS, диски больше 2 ТиБ целиком.

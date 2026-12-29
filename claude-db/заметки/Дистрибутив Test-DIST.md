---
тип: заметка
тема: дистрибутив
статус: готово
обновлено: 2026-12-14
суть: 'Live-ISO + онлайн-установщик; 2026-11-21 установка на железо и Wi-Fi от юзера РАБОТАЮТ'
раньше: project_test_dist
---
# Дистрибутив Test-DIST

2026-11-19 репо pablaofficeal/PureC-OS-Test-DIST (папка в корне ядра). «Как Ubuntu с нашим ядром»: Live-ISO сразу в стол под ROOT (пользователь live убран 2026-11-19 по просьбе: у него не было пароля для sudo), установщик ставит набор ОНЛАЙН (pkg -S по /etc/distro-packages, правка в Core-Programs c429663; ядро всё равно копирует весь образ по manifest — вопрос «честно онлайн» пользователю задан, не решён). Состав — все пакеты Trusted + curl.
Сборка: `make` в папке дистра → build.sh (родитель: make kernel programs, pkg host, Core-Programs packages — только сборка, без правок) → scripts/stage.sh → scripts/mkiso.sh → out/purec-test-dist.iso (~371 МБ). Профиль: profile/packages.txt, profile/overlay (desktop.service от root (HOME=/root); на live /home пустой (tmpfs), в образе нет chown; display-manager отключён; etc/live-files удаляются установщиком).
Ядро: лимит initramfs поднят 512→4096 файлов (было 765 → паника «cannot mount initramfs»), manifest 64→512 КиБ.
ПРОВЕРЕНО в ВМ PureC-DIST: стол, терминал, автовход. installer запускать прямо из терминала. 2026-11-21 ПРОВЕРЕНО НА ЖЕЛЕЗЕ (ASUS, диск через USB→SATA переходник): установка, загрузка с root=UUID, вход юзером test, Wi-Fi iwx на открытой сети, DHCP; долго работало без падений. Чинили: установщик зовёт `mkinitcpio -u -r <disk>2 -b /boot` (раньше брал корень Live); block_device_raw_run не умел USB (ломал find_esp и SYS_DISK_IO → mkinitcpio/fdisk/blkid на USB); Wi-Fi syscalls пускали только NET_ADMIN → добавлен sudo_may_manage_network (root/сессия/wheel). Шумные FAIL xhci на портах 9/10 (веб-камера с CONFIG 710 > буфер 512, BT) безвредны.
Пересборка ISO: просто `make` в папке дистра, core-пакеты берутся свежие из родителя.
Связано: [[Правила]], [[Core-Programs и ISO из пакетов]], [[Пакетный менеджер pkg]].

**2026-12-14:** тестовая ВМ теперь «PureC-OS-Dev» (PureC-DIST больше нет), DVD = PureC-OS-Test-DIST/out/purec-test-dist.iso, serial → ~/.cache/purec-vm/serial.log. ISO собирать ТОЛЬКО `./build.sh` в папке дистра (JOBS=6 nice -n 19), НЕ `make iso` — пользователь велел; перед запуском pgrep, не мешать его сборкам.

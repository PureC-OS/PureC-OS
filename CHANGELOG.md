# Changelog

Изменения PureC OS разложены по версиям в папке [`CHANGELOG/`](CHANGELOG/). Новые версии сверху.

| Версия | Главное |
|---|---|
| [V2.3.1](CHANGELOG/v2/v2.3.0/v2.3.1.md) (готовится) | DRM в ядре (`/dev/dri/card0`) и `ioctl`, общий слой для драйверов, e1000 не виснет под нагрузкой, Kconfig, ABI ядра и libc в одном месте, `malloc` не раздувает память, Qt 6, Ladybird и `std` для Rust пакетами, новый блокнот с дизассемблером и псевдо-C, `pkg` 1.3.1 |
| [V2.3.0](CHANGELOG/v2/v2.3.0/v2.3.0.md) | LLVM 23.1.8 с clang и lld внутри системы, `std` для Rust, FFmpeg 9.1, первая страница в Ladybird, звук из программ, быстрые `memcpy` и показ видео, параллельный `make -jN`, починены своп, сигналы, `execve` и `epoll`, образ ядра с раздельными правами на память |
| [V2.2.0](CHANGELOG/V2.2.0.md) | Аварийная rootfs-консоль `/sbin/emergency` вместо паники при неудачном `root=UUID=`, `/proc/rootfs` и syscall `root_retry`; Новая паника: коды остановки, регистры всех CPU, мини-ядро сохраняет дамп в RAM и перезагружает машину, `/proc/sysrq-trigger`; `make iso` собирает только ядро и консольные утилиты, порты, стол и пакеты вынесены в PureC-OS-Test-DIST; Планировщик с EEVDF и очередями по CPU, исправления сети на железе (iwx, ARP, getaddrinfo), NetSurf и curl на OpenSSL; libc в отдельном репозитории PureC-LibC, libm отдельной библиотекой (`libm.so.6`) с новыми `exp`/`exp2` и тестами против MPFR; крошечный initramfs (644 КиБ вместо 24.8 МиБ) и смена корня в ядре; ext2, FAT32, AHCI, ATA, xHCI и EHCI стали модулями; реестр ФС и блочных драйверов; ФС по экземплярам (несколько томов ext2/FAT32 сразу, mount namespaces); `mkinitcpio` по `/etc/kernel/manifest.conf`; тикless-простой и MWAIT, калибровка TSC по PIT, быстрая консоль на VMSVGA 3D, новый Rust-стол 3.0.0 и Wi-Fi без root; порт Python 3.14 и SQLite 3.55, самосборка ядра внутри ОС без обходов; начат порт на ARM64 (aarch64, QEMU virt, ACPI, GICv3); запись klog мимо ФС на диск убрана (портила ESP) |
| [V2.1.0](CHANGELOG/V2.1.0.md) | Самый большой релиз: `syscall`/`sysret` и таблица вызовов, namespaces и `mount`, `sudo` через setuid, `kmalloc`, page cache, очереди ожидания, динамическая линковка, GCC 16.2 с g++, binutils и NASM внутри ОС (ядро собирается в самой системе), OpenSSL 4.1.1, WPA2 на Intel AX201 |
| [V2.0.0](CHANGELOG/V2.0.0.md) | Сетевой стек и время в userspace, userland вынесен из ядра, ISO из пакетов, x86_64-код в `src/arch`, pkg 1.3.0, порты пакетами в Trusted |
| [V1.2.29](CHANGELOG/V1.2.29.md) | Новые драйверы, улучшенный аллокатор, утилиты для сети и времени |
| [V1.2.28](CHANGELOG/V1.2.28.md) | Права доступа и аккаунты, новый установщик, драйвер RNG, ext2 без заглушек, VFS на таблице монтирования, процессная модель и GNU Make, SDL2 и Chocolate Doom, libm |
| [V1.2.27](CHANGELOG/V1.2.27.md) | Lua 5.4 и MicroPython, hosted libc |
| [V1.2.24–V1.2.26](CHANGELOG/V1.2.24-V1.2.26.md) | Формат `.so` (ET_DYN): userspace, модули ядра, рантайм tcc |
| [V1.2.22–V1.2.26](CHANGELOG/V1.2.22-V1.2.26.md) | OOM, планировщик, SMP, консоли, тесты |

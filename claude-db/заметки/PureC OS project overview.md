---
тип: заметка
тема: планы
статус: устарело
обновлено: 2026-10-29
суть: '64-bit OS in C/asm; kernel, SMP, Ring-3, GUI, networking, filesystems, active TODOs'
раньше: project_purec_os
---
# PureC OS project overview

PureC OS is a 64-bit operating system written in C and x86_64 assembly (a bit of C++20), bootstrapped by Limine bootloader.

**Why:** Personal OS development project by pablaofficeal.

**How to apply:** Use this context to understand the scope and architecture when helping with kernel, drivers, userspace, or toolchain tasks.

## Structure

- `src/` — kernel source: arch, boot, drivers, fs, gfx, kernel, lib, libaudio, libc, libfs, libgui, mm, net, userspace, programs, wallpapers
- `acpi/` — ACPI subsystem submodule (uACPI, battery, EC, sensors, S5 shutdown)
- `tcc/` — TCC C compiler port (runs inside the OS for Ring-3 programs)
- `userspace/` — Rust + C desktop environment and Ring-3 applications
- `libxcrypt/` — SHA-512 / `$6$` password hashing
- `wolfssl/` — TLS/crypto library
- `purec-notepad-os/` — standalone Notepad app with its own syscall/GUI libs
- `lang/` — custom language (Rust)
- `bin/` — compiled artifacts: kernel ELFs, modules (.ko/.so/.elf), libs, iso_root
- `tests/` — unit tests (C) + QEMU smoke tests (Python)
- `mk/` — build helpers (build_db.py, gen_assets.py, ksyms.py, toolchain.mk)
- `docs/` — ADRs covering kernel API, VFS, Ring-3, initramfs, GUI, audio, network

## Key features

- SMP (multi-core, per-CPU GDT/IDT/TSS, IPI, TLB shootdown)
- Ring-3 user processes with PIE/SO dynamic linking (ET_DYN, RELA)
- VFS + FAT32 + EXT2 (EXT2 bare-metal bugs pending)
- Network: e1000, e1000_82543gc, PCnet Am79C970A (VirtualBox/QEMU); AR9285 Wi-Fi (WIP)
- PureGUI window manager (now in Ring-3)
- PureAudio audio library
- ACPI (AML parser via uACPI, temperature, battery, shutdown)
- ~100 syscalls

## Active TODO areas (open items)

- Ring-3 migration: remaining Ring-0 programs to move to Ring-3
- Wi-Fi: lift rfkill on AR9285, build proper network backend, test on bare metal
- ACPI: fan speed, battery readout on bare metal, temperature on older CPUs
- Filesystem: EXT3 (new), TmpFS in /tmp (EXT2 bare-metal panic уже исправлена, 2026-10-28)
- Открытые баги с железа (2026-10-28): (1) клавиатура: в консоли одна клавиша печатает два символа + подлагивает; (2) GUI: окна Мониторинг и Device Manager гоняются друг за другом по перекрытию (z-order/фокус); (3) в установщике пропадает рамка; (4) на установленной системе Limine паникует на первом пункте (не находит основное ядро), грузится только пункт kernel fallback
- Переделка ФС под Linux (ветка vfs-rework, 2026-10-28): готовы 1-5: таблица монтирования + vfs_fs_ops, devfs (/dev), procfs (/proc), tmpfs (/tmp,/run; live: /var,/home,/root), FHS-раскладка (манифест assets/manifest.txt, /etc из rootfs/etc), таблица алиасов старых путей (src/fs/vfs_alias.c), композитор подключён к оконному менеджеру, vfs_selftest в загрузке. 2026-10-28 ветка vfs-rework откачена на dfd6fdf по просьбе пользователя (после правок sysfs и переноса модулей в /lib/modules на VirtualBox появилась высокая нагрузка CPU и установленный диск не грузился); откаченные коммиты сохранены в ветке backup/vfs-rework-before-rollback (sysfs 15f2076, модули в /lib/modules a7f09a3/52117f3, fix block_device_is_ready cc9d3ac). Осталось: sysfs, перенос модулей/firmware в /lib/modules и /lib/firmware, этап 6 (права rwx, uid/gid, /etc/passwd, /home/<user>) + хвосты: паника Limine на 1-м пункте установленного ESP (make_esp_image.sh), установщик из установленной системы не работает (нет /boot/esp.img)
- Этап 6 vfs-rework (2026-10-29, не закоммичено, ветка vfs-rework): права rwx (src/fs/vfs_perm.c, проверки в vfs.c, root обходит), uid/gid в процессе, syscalls 309-318 (getuid/chmod/chown/user_lookup/getrandom/session_begin), права и владелец хранятся в inode ext2 (src/fs/ext2/meta.c; там же теперь реальные unlink/rename/move, тест tests/ext2_meta_test.c). Драйвер RNG: src/drivers/random (random.so, Hash_DRBG на pure_sha512 из libxcrypt), фасад src/kernel/random/krandom.c. libxcrypt убран из ядра, собирается в bin/lib/libpurecrypt.a. Установщик переделан (hostname, root-пароль, обычный пользователь; src/programs/installer/setup.c; ядро пишет /etc/passwd,shadow,group,hostname и /home/<user> в src/fs/install.c). login (src/programs/login) проверяет пароль по /etc/shadow, в live-режиме без shadow входит как root. В libxcrypt исправлен баг: соль на «r» ломала verify (не закоммичено в сабмодуле). Часы (2026-10-29): RTC+wallclock в src/kernel/time, syscalls 319-321, libc time/clock_gettime/stat с mtime, ext2 пишет времена, исправлен inode (links на +26, gid не 1). Это пункт 6 из списка «что мешает порту make» (остальное: нет sh, нет pipe/dup2, нет opendir/readdir, сигналы-заглушки); desk_datetime (Rust) ещё не переведён на SYS_TIME_GET. Осталось: сессия не проверена на железе, e2e установки не гонял, ext3, жёсткие/символические ссылки в ext2
- SDL2/OpenGL план (2026-10-29): композитор уже хранит ARGB-буфер на окно (src/gfx/compositor.c, w->pixels), нужен compositor_blit + syscall + pc_blit; затем расширенные события ввода (key up, сканкоды, колесо), libm (сделана, libm.c на x87), потом TinyGL/PortableGL. Блит сделан 2026-10-29 (SYS_FB_BLIT 322, compositor_blit, pg_window_blit, gltest на нём), живьём НЕ проверен: qemu из системы пропал, есть только VirtualBox и SDL2 с кастомным бэкендом без потоков. Аппаратного GL нет. Порт make: нужны mtime (сделано), opendir/readdir, posix_spawn с кодом возврата, sh -c.
- Bare metal (i5-1235U): 2026-10-28 исправлены лаги/пропадание USB-мыши (xHCI lock + endpoint reset) и добавлен cpufreq HWP, коммит 39c55d9; есть ещё несколько багов, будем разбирать
- Security: file rwx permissions, multi-user /home
- SO/dlopen: SYS_dlopen/dlclose/dlsym stubs → real dlfcn, migrate all programs to PIE
- Drivers manager: full kmod .so cutover, /dev/acpi_device, touchpad via I2C

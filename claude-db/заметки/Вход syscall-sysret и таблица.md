---
тип: заметка
тема: ядро
статус: готово
обновлено: 2026-11-26
суть: 'int 0x80 убран; шаг 2 сделан 2026-11-26: .tbl, sys/<подсистема>/, номера с 0, Trusted пересобран, ВМ ок'
раньше: project_syscall_abi
---
# Вход syscall-sysret и таблица

Шаг 1 (2026-11-23): int 0x80 убран, вход syscall/sysret, ABI регистров как Linux, проверено в ВМ.

Шаг 2 (СДЕЛАН и проверен в ВМ 2026-11-26: vim/терминал/sh работают; все 30 пакетов Trusted пересобраны и запушены; грабли — номера были зашиты в ld-purec.so.1; план был, план в h.txt): src/arch/x86_64/entry/{entry_64.asm, syscall_64.c, syscalls/syscall_64.tbl}; syscall.h генерируется из .tbl; обработчики в src/kernel/syscall/sys/<подсистема>/<подсистема>.c (fs, process, signal, thread, mm, event, net, wifi, user, tty, display, audio, disk, system) + sys/common.
Номера ПЕРЕНУМЕРОВАНЫ подряд с 0 (решение пользователя) — ABI ломается, libc (Core-Programs/libc/include/purec/abi/syscall.h) и все программы/пакеты Trusted пересобирать.

**Why:** порядок как в Linux, вместо огромного switch в syscall.c.
**How to apply:** новые вызовы — строка в .tbl + sys_* в нужной подсистеме; номера не держать руками.

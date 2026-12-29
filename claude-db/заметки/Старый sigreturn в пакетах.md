---
тип: заметка
тема: libc
статус: готово
обновлено: 2026-12-08
суть: '2026-12-08: 0x152 вместо 61 → #GP; ВСЁ переопубликовано 2026-12-08, скан 0'
раньше: project_stale_sigreturn
---
# Старый sigreturn в пакетах

На железе git упал (exception 13, rip в `__purec_sigreturn`: `mov $0x152,%eax; syscall; hlt`). Ядро знает sigreturn только как 61 (`src/arch/x86_64/entry/syscalls/syscall_64.tbl`), совместимости для 338 нет.

Скан всех ELF в Trusted показал старый номер почти везде. 2026-12-08 переопубликованы (Trusted 8110781): accounts, core-tests, coreutils, disk-utils, doom, init, installer, sh, system как 1.1.0-6, pkg 1.3.0-6 (плюс ранее libc/net-tools 1.1.0-6). Порты git 2.56.1-4, vim 9.2-4, make 4.4.1-4, lua 5.4.8-4, micropython 1.0.0-4, tcc 0.9.28rc-4, nasm 3.02-2, binutils 2.47-2 переопубликованы (Trusted c36a358); контрольный скан всего Trusted: 0 старых sigreturn. Сборка портов: mk/pkg/ports.py --only NAME --pkgrel N --sign KEY. Грабля make: libc теперь сама даёт memrchr, gnumake misc.c дублирует → собирать с -DHAVE_MEMRCHR=1 (лучше прописать в src/make/config.h).

**How to apply:** после любой смены ABI сканировать ВСЕ пакеты Trusted на старые номера в `__purec_sigreturn` (awk по objdump, см. [[Правила]]); пакет считать исправленным только если 0 битых ELF. Связано: [[Вход syscall-sysret и таблица]], [[Правила]].

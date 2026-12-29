---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-23
суть: 'работает в ВМ и на железе; экран отстаёт от быстрого ввода'
раньше: project_vim_tty
---
# Vim, ANSI-tty слой

Цель: заставить работать Vim (исходники в `vim/`, патч 9.2.1252) в терминале PureC OS. Сделано 2026-10-30, пользователь коммитил по ходу (коммиты 00eaabf, 71f1a8a).

Что сделано:
- `src/drivers/display/console_vt.[ch]` — модель экрана и ANSI/VT парсер без привязки к железу (CUP/CUU/CUD/CUF/CUB, ED/EL, IL/DL, ICH/DCH/ECH, SU/SD, DECSTBM, SGR 16 цветов + 256/RGB в приближении, DECSC/DECRC, DSR 5n/6n, DA, ?25, ?7, ?1). `gop.c` даёт ему ops (draw_cell/fill/scroll/reply/mode), в слоте консоли поле `vt`.
- `src/kernel/tty/tty.[ch]` — одна глобальная tty: termios, winsize из консоли, очередь ввода 512 байт с escape-последовательностями, `tty_read` с VMIN/VTIME. Клавиатура (`keyboard.c`) пишет в неё в `kbd_push`/`special_push`, только пока ICANON выключен.
- Syscalls 354 SYS_TTY_READ, 355 SYS_TTY_IOCTL, 356 SYS_POLL. libc: `src/libc/tty.c` (tcgetattr/tcsetattr/cfmakeraw/ioctl/poll/select), заголовки termios.h, sys/ioctl.h, poll.h. `read(0)` и `fgetc(stdin)` идут в SYS_TTY_READ, если tty в raw.
- `TERM=xterm` ставят terminal/shell.c и sh/main.c. Клавиши сверены с `builtin_xterm` в vim/src/term.c.
- Host-тесты: `make test-console-vt`, `make test-tty`.

Режимы-совместимость: пока ICANON включён, всё как раньше — `\b` стирает символ (на этом держатся эхо терминала и sh), `\n` = CR+LF. В raw `\b` только двигает курсор, `\n` зависит от OPOST|ONLCR. При выходе процесса, менявшего termios, `tty_process_exit` возвращает дефолт.

**Why:** Vim двигает курсор, красит текст через `ESC[...` и требует raw-режима, размера окна и poll с таймаутом.

**How to apply:** не проверено в ВМ/QEMU (в этой среде его нет) — только сборка и host-тесты. Не сделано: альт-экран (?1049/?47, нет аллокатора для снимка), SIGWINCH, ISIG/Ctrl-C в raw, канонический режим внутри ядра (echo/erase остаются в программах), мышь, Alt-комбинации, POLLRDNORM/POLLWRNORM. Сборка Vim есть: `mk/vim/` (свой auto/config.h вместо configure, FEAT_TINY, builtin xterm termcap, без tgetent), цель в src/programs/Makefile, /usr/bin/vim и /etc/vimrc в assets/manifest.txt; в libc добавлены bsearch/chmod/fchmod/rmdir. На хосте проверено: те же исходники + config.h в pty, вывод Vim через console_vt совпал с pyte на 8 сценариях. На самой ОС Vim НЕ запускался. Если упадёт при старте — первым делом смотреть ioctl/TIOCGWINSZ, select/poll, чтение /etc/vimrc через fopen, стек. Связано: [[Процессная модель]].

2026-11-23: Vim ПРОВЕРЕН в ВМ и на железе, работает. Единственная проблема — экран отстаёт от ввода при быстром наборе (кандидат на починку: console_vt/tty/poll). ported-software.md и CHANGELOG исправлены.

---
тип: заметка
тема: графика
статус: готово
обновлено: 2026-11-12
суть: 'pty в ядре, xterm-эмулятор, вкладки, sh с историей/Tab; ПРОВЕРЕНО в ВМ 2026-11-12'
раньше: project_terminal_pty
---
# Новый терминал + pty

2026-11-12 терминал переписан: kernel/ipc/pty.c (дисциплина строк, ISIG -> сигнал всем с stdin=этой pty, т.к. групп процессов нет), SYS_TTY_IOCTL получает fd в a3, TTY_TIOCSPGRP_PID 0x5410, FD_KIND_PTY 5. libc openpty/pc_openpty/pc_tty_ioctl. programs/terminal: vt.c (xterm-подмножество, alt screen, 256/truecolor, DEC graphics, scrollback 3000), main.c (вкладки, JetBrains Mono PGF_MONO*, системная тема). sh: edit_line в raw-режиме (история ~/.sh_history, Tab-дополнение, PS1 \u\h\w), игнор SIGINT в интерактиве. ksyms cap 8192 (linker-limine.ld + mk/ksyms.py). Старые builtins терминала (ping/stat/inode/...) удалены — возможно стоит вернуть как отдельные программы.

**Why:** старый терминал рисовал через ядерную консоль и глобальный tty — мешало выносу видеосервера.

**Проверено в ВМ 2026-11-12:** вкладки, Ctrl+C (^C), история стрелкой, Tab-дополнение (список при неоднозначности), пайпы, man/пейджер, vim, tcc+запуск — всё работает. Новая вкладка: Ctrl+Shift+T, закрыть Ctrl+Shift+W.

**How to apply:** хост-тест vt есть в scratchpad (не в репо). SIGWINCH нет в ядре — программы узнают размер только через TIOCGWINSZ. Связано: [[Видеосервер в userspace + libgui 2]], [[Vim, ANSI-tty слой]].

2026-11-12: закрытие вкладки оставляло зомби sh (waitpid WNOHANG сразу после kill возвращал 0, PID забывался). Исправлено очередью reap_pids в main.c, добивается в цикле. Проверено пользователем в ВМ: зомби пропадают.

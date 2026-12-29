---
тип: заметка
тема: ядро
статус: готово
обновлено: 2026-11-15
суть: 'vtcon, getty/inittab; src/userspace и композитор удалены 2026-11-15'
раньше: project_vt_console
---
# Ядерные консоли tty1-6, стол удалён из ядра

2026-11-15 сделано по просьбе пользователя («как в Linux», «убрать стол из ядра совсем», фокус дальше на ядре):
- src/kernel/tty/vtcon.c: 6 VT (pty с ядерным master, pty_create_kernel), шрифт vt_font.c 8x16 (mk/gen_vt_font.py), теневой буфер + gop_vt_blit, Ctrl+Alt+F1-6, F7 = экран владельца DISPLAY_CLAIM (vtcon_graphics_claimed из display_owner.c). Поток vtcon также опрашивает мышь, USB hotplug, idt_check_interrupt_rates, keyboard_poll / display_owner_pump.
- klog → tty1 (после открытия tty1 getty только WARN/ERROR; verbose/loglevel=7 — всё). Запись /kernel.log: kernel/diagnostics/klog_disk.c.
- /dev/tty1..6,/dev/tty0,/dev/console,/dev/tty (open_tty в fdtable.c). Syscalls 412 VT_ACTIVATE, 413 VT_ACTIVE. 411 GUI_START удалён.
- Userspace: init (inittab: sysinit/wait/once/respawn/graphical), getty, utils chvt/tty, /proc/cmdline.
- УДАЛЕНО: src/userspace/*, gfx/compositor.c, gop_console_*, GUI/окна/блит/рисование syscalls, desktop=rs, gui=kernel, startgui. .desktop → assets/applications/.

**Why:** пользователь переходит от «пользовательской ОС» к работе над ядром; графика вернётся отдельным видеосервером в userspace.

**How to apply:** проверено пользователем в ВМ (до удаления стола): переключение tty и вход getty работают. После удаления стола в ВМ не проверено. GUI-программы (libgui pg_window_*) без displayd не работают — это ожидаемо. Не сделано: UTF-8 в консоли, SIGWINCH, scrollback, VT_PROCESS-переключение при владельце экрана, смена разрешения (SYS_DISPLAY_SET_MODE удалён). Связано: [[Видеосервер в userspace + libgui 2]].

2026-11-15 (позже): initramfs почищен от графики (assets/manifest.txt, -87 записей; assets/manifest-new.txt пользователь велел НЕ трогать — его fallback). gen_assets: strip --strip-debug ELF (кроме /lib/modules, .o/.a) + дедуп одинаковых файлов жёсткими ссылками cpio; ядро initramfs.c резолвит ссылки (ino/nlink). Пользователь удалил bin/ (clean) — после этого полный make iso не гонял.

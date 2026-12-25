---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-16
суть: 'QtGui+QPA purec, qt-login с фолбэком, qt-terminal; не проверено в госте'
раньше: project_qt_gui_apps
---
# Qt GUI-приложения

Решение пользователя (2026-11-08): терминал и экран логина переделывать на Qt, C-версии оставить как фолбэк. Терминал Qt пока пробный, отдельный ярлык.

Сделано: mk/qt/configure.sh с Gui+Widgets (нужен -DINPUT_opengl=no), QPA-плагин в mk/qt/qpa-purec (одно окно на процесс поверх pg_window_*, опрос таймером 8 мс), qt-apps/ (common, terminal, login), `make qt-apps` кладёт qt-terminal и qt-login в bin/programs, манифест и шрифты DejaVu в assets/fonts. Ядро: userspace.c launch_login пробует /usr/bin/qt-login, при коде != 0 запускает /bin/program/login. Сборка и линковка проходят (по 26 МБ), ядро собирается.

**Why:** старый C-терминал и логин некрасивые и устарели.

**How to apply:** в ВМ ничего не запускали; ISO не пересобирали. Следующее: `make iso PUREC_DYNAMIC=1`, сказать пользователю перезагрузить ВМ, проверить qt-login и qt-terminal. Артефакты bin/cxx-stage, bin/sysroot, bin/qt-build пересобраны с нуля 2026-11-08 (были удалены). Ограничения: нет PTY (vim в qt-terminal не заработает), всплывающие окна Qt не рисуются, ввод для команды строчный. Связано: [[Порт Qt 6.12.0]], project-rust-desktop.

**2026-11-16 ПЕРЕЗАПУСК на video-backend.** Старые qt-apps удалены пользователем 15.11; bin/sysroot, qt-src, cxx-libs тоже не было — пересобрано: mk/cxx/fetch.sh + build.sh (флаги THREADS/EXCEPTIONS/LOCALIZATION/WIDE/FS/RANDOM=ON) ~1 мин, mk/qt/fetch.sh, configure.sh, cmake --build bin/qt-build, install → bin/sysroot; ВСЯ сборка Qt ~6.5 мин (не «час» — я соврал с оценкой). Собирать ТОЛЬКО nice -n 19 и -j4: -j12 пользователь ругал (лагает Hyprland). QPA-плагин mk/qt/qpa-purec ПЕРЕПИСАН на libvb (много окон, QSocketNotifier, CSD-заголовок QPainter 26px с крестиком, popups=ROLE_POPUP, CONFIGURE для позиции, HID→Qt keys, Ctrl-символы); при изменении плагина нужна пересборка Qt (patch.sh копирует его в qtbase). Терминал — отдельный репо pablaofficeal/PureC-OS-QT-Terminal (сабмодуль programs/PureC-OS-QT-Terminal): src/vtscreen (xterm, хост-тест 14/14), ptysession (openpty; pty.h без extern "C" — оборачивать), terminalwidget, main (вкладки), Makefile `make [package]` → bin/repo/qt-terminal-1.0.0-1 (шрифты в /usr/share/qt-terminal/fonts). DejaVu добавлены в манифест образа /usr/share/fonts. В ВМ не проверено. Дальше: экран логина (display-manager.service).
**2026-11-16 экран логина:** репо pablaofficeal/PureC-OS-QT-Login (programs/PureC-OS-QT-Login): src/session.cpp (users из /etc/passwd, account_login из src/programs/accounts — собирается в CMake из основного дерева + libpurecrypt, fork+pc_setgid/pc_setuid → /usr/bin/desktop-rs с env, waitpid), src/main.cpp (полноэкранный, часы, плитки пользователей, Restart/Power off), units/display-manager.service (Requires videod). userspace 2.0.2: «Log out» в меню питания (если есть /usr/bin/qt-login), desktop.service ConditionPathExists=!/usr/bin/qt-login. QPA ждёт videod до 5 с. qt-terminal 1.0.1. Пакеты собраны, в ВМ не проверено.
**2026-11-16 ПРОВЕРЕНО В ВМ:** qt-login после установки показался (часы, дата, хост, плитки test/root, Restart/Power off), вход root/0000 → desktop-rs как сессия, Qt-терминал с цветным PS1 root@purec. Баг: часы стола жили своей жизнью (desk_datetime: /purec/datetime.cfg + uptime) — переделано на SYS_TIME_GET (purec::fb::wall_clock, unix+tz), ручная установка = смещение; userspace 2.0.3 собран, в ВМ ещё не стоит. Пайплайн CI пользователь писать НЕ захотел — релизы выкладывает сам.

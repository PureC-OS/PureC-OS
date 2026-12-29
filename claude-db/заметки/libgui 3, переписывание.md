---
тип: заметка
тема: графика
статус: готово
обновлено: 2026-11-17
суть: 'отдельный репо, только pkg, поверх libvb, retained-виджеты на C, старый API выкинут'
раньше: project_libgui3
---
# libgui 3, переписывание

2026-11-17 пользователь: libgui полностью переписать, выкинуть из ядра/образа, собирать и выпускать ТОЛЬКО через pkg, работает с видеосервером.

Решения (ответы на вопросы):
- Отдельный GitHub-репо как video-backend; пока пишу в папку `libgui/` в корне, пользователь сам создаст репо и подключит сабмодулем.
- Старый API pg_window_* НЕ сохранять (SDL purec-драйвер, NetSurf libnsfb/purec.c, src/doom его используют — ломаются, переводить потом на новый API или libvb).
- Объём: «всё что сейчас, только с новой хуйней» — весь функционал старой libgui (холст pgc_*, шрифты Noto/JetBrains, иконки MDI, 11 тем, все виджеты pgu_*) на новой архитектуре.
- C, retained-дерево виджетов с колбэками, библиотека сама считает damage.
- Старая libgui мертва: звала удалённые 2026-11-15 GUI-syscalls ядра.

Связано: [[Видеосервер в userspace + libgui 2]], [[Пакетный менеджер pkg]], [[Userspace v2]].

**Статус 2026-11-17 (сделано, собрано, в ВМ НЕ проверено):** репо `PureC-OS-LibGui` (сабмодуль в корне, создал пользователь, коммитит сам по ходу; demo/ и tests/ он УДАЛИЛ из репо — галерею и тесты держать вне репо). Версия 2.0.0, пакет `libgui` (usr/lib/libpg.a + usr/include/pg/*.h, depend video-backend>=1.1.0), выложен в Trusted через publish.py (не закоммичено). Файлы: src/app.c (цикл poll, таймеры, fd), theme.c (11 тем, PG_THEME/~/.config/purec/appear.ini//config/appear.ini, опрос mtime), widget.c, window.c (CSD 34px, края, popup), containers.c (box/grid/stack/scroll/card), widgets_basic/input/choice.c, canvas.c+font_data.c, tools/gen_font.py. Хост-тест: scratchpad pgtest/run.sh (fake_vb.c + pg_test.c + pg-gallery.c, ASan) 36/36 — при потере scratchpad галерея в git `472f078:demo/pg-gallery.c` сабмодуля. Из основного репо удалены src/libgui, mk/gen_pg_font.py, из mk/main.mk libgui/SDL/doom/chocolate, из манифеста libpuregui/pguiw/doom/sdltest. Дальше: проверить в ВМ (pkg -S libgui, собрать галерею), перенести SDL-драйвер/doom/NetSurf (пользователь выбрал «пока выключить»).

**2026-11-17 позже: qt-login, qt-terminal, settings переписаны на C + libgui 2.1.0 (собрано, хост-тесты, в ВМ НЕ проверено).** Те же репо/сабмодули programs/PureC-OS-QT-*, PureC-OS-Settings; имена пакетов и бинарников прежние (на /usr/bin/qt-login завязан desktop-rs), версии 2.0.0, свой Makefile (make / make package → bin/<имя>/), libpg+libvb статически, depend только video-backend. Терминал: src/vt.c (порт VtScreen), ptysession.c (НЕ называть pty.h — перекрывает <pty.h>), term.c, main.c (своя полоса вкладок). Settings: ui.c (оверлей: тост, диалоги confirm/password, tile, hero), page_*.c по спецификации, sysapi.c прежний; миниатюр обоев нет. libgui 2.1.0: pg_hold, pg_theme_preview, затирание буфера entry, фикс зацикливания pg_shutdown. Хост-тесты в scratchpad pgtest: term_test.c (настоящий pty+/bin/sh), settings_test.c (+fake_sysapi.c из ~/.cache/purec-vm/settings-host без vb_*), login_test.c (+fake_session.c). Пакеты собраны и подписаны, в Trusted НЕ выложены — publish классификатор запретил без явного разрешения пользователя.

**2026-11-17 переименование (пользователь: «зачем называть Qt, если это не Qt»):** пакеты/бинарники `login` (/usr/bin/login; консольный вход getty сам проверяет пароль, /bin/login не вызывает), `terminal`, `settings`; репо и пути сабмодулей НЕ переименовывать (programs/PureC-OS-QT-Login/-QT-Terminal). Выход сборки bin/login, bin/terminal, bin/settings. login/terminal: --conflict qt-login/qt-terminal (в pkg нет replaces). userspace 2.1.2: LOGIN_PROGRAM и desktop.service → /usr/bin/login. Trusted: выложены login, terminal, settings 2.0.0, libgui 2.1.0, userspace 2.1.2; registry.conf + PureC-OS-LibGui, PureC-OS-Settings; описания из .PKGINFO в repository.conf. Проверка подписей: scratchpad verify.py (ключ rootfs/etc/pkg/keys/purec.pub, ECDSA P-256 SHA-512) — repository.conf однажды оказался с битой подписью после правки, всегда проверять после подписи.

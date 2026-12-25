---
тип: заметка
тема: порты
статус: в работе
обновлено: 2026-12-22
суть: '2026-12-22: стол PureC РАБОТАЕТ на Wayland в ВМ, videod 2.0.0 «Пиздобол», libvb поверх wayland-client; хвосты NetSurf/SDL/Trusted внутри'
раньше: project_wayland_port
---
# Порт Wayland

2026-12-22: ядро и libc доделаны под libwayland (подробности в CHANGELOG V2.3.0). libffi 3.8.3 и wayland 1.26.0 собраны без патчей пока только в scratchpad, клиент+сервер прошли 9/9 в QEMU без KVM. На железе НЕ проверено.

**Решение пользователя 2026-12-22: videod ПОЛНОСТЬЮ заменить на Wayland** (не держать два протокола рядом).
**Why:** он отказался от моего варианта «Wayland внутри videod рядом с родным протоколом».
**How to apply:** Дальше: рецепты mk/libffi и mk/wayland в Test-DIST, пакеты, проверка в ВМ, композитор, перевод клиентов libvb. Подтверждено им 2026-12-22: композитор пишем на C. Мои предложения, отдельно не обсуждались: свой композитор поверх libwayland-server (не Weston/wlroots), libvb оставить тонкой обёрткой над wayland-client, videod удалить, когда стол заработает на новом.

Грабли: libffi configure с явным --build, иначе бинарник PureC запускается на хосте и крутится; обёртка x86_64-purec-gcc не знает -pthread (вырезать); PUREC_ROOT = корень ядра, PUREC_BIN_DIR = bin; scanner брать с хоста (-Dscanner=false). QEMU: -accel tcg -cpu max,-monitor (KVM конфликтует с VirtualBox, mwait в TCG даёт #GP); /dev/kmsg берёт только первую запись с открытия.

Пользователь сам коммитит из VS Code параллельно с моей работой. См. [[POSIX-пробелы для Qt 6]], [[Видеосервер в userspace + libgui 2]].

2026-12-22 этап 1: рецепты mk/libffi, mk/wayland (selftest.c, cross.ini.in) в Test-DIST, пакеты libffi и wayland в ports.py собираются, /usr/bin/wayland-selftest проходит в QEMU. Не закоммичено мной, не выложено. ПРОВЕРЕНО в ВМ PureC-OS-Dev 2026-12-22: ядро 2.3.0-dev-v1, wayland-selftest 9/9. Дальше этап 2: композитор (xdg-shell, wayland-protocols, libxkbcommon); имя и репо выбирает пользователь.

2026-12-22 этап 2, код написан: Test-DIST/video-backend/compositor/ (main, output, surface, shell, seat; ~2600 строк C), protocol/*.xml, demo/wl-demo.c, `make compositor` → bin/video-backend/videod-next и wl-demo. Имя остаётся videod, версия 2.0.0, кодовое имя «Пиздобол» в --version. Старый videod.c не тронут до перевода libvb. Есть: wl_compositor, subcompositor, shm, xdg-shell v4, xdg-decoration (рамки сервера), seat, output. Нет: wl_data_device (GTK без него не стартует), layer-shell, foreign-toplevel, смены режима, раскладок кроме us.
Проверено ТОЛЬКО на хосте (заглушки purec.h: FB=файл, ввод=FIFO, ASan+UBSan): окна, таскание, ресайз, меню, Alt+Tab, kitty работает. ЗАПУЩЕНО в ВМ PureC-OS-Dev 2026-12-22 (1920x1080): окна, мышь, клавиатура работают, выход по Ctrl+Alt+Backspace возвращает старый стол. Хост-стенд лежал в scratchpad/host (drv.py, t2.py), может пропасть.
QEMU пользователь удалил с хоста 2026-12-22 в 14:43, не ставить без спроса.
Запуск пробы в ВМ: юнит /etc/init/system/wltrial.service → /home/test/wl.sh (гасит старый стол, запускает ~/videod-next и два wl-demo, после выхода поднимает стол обратно); новый бинарник везти curl с http.server 8099. chvt при живом столе не работает. Мигание курсора: новый курсор рисовать ДО стирания старого (output.c present/cursor_update), пользователь ещё не подтвердил.

**2026-12-22 вечер: ПЕРЕЕЗД СДЕЛАН в ВМ PureC-OS-Dev.** videod 2.0.0 = композитор (video-backend/compositor + data.c, desktop.c, protocol/purec-shell-v1.xml), client/vb.c переписан поверх wayland-client, ABI libvb.so.1 прежний (1.4.0, 44 функции). Старые login/terminal/settings/files/monitor/strace работают БЕЗ пересборки. Ставить вместе: libc (нужен open_memstream; пакет libc 1.1.0-7) + video-backend 2.0.0-1 + userspace 3.0.0-1. Перезапуск стола: юнит wltrial. Откат: /home/test/old в ВМ.
Хвосты: NetSurf не собирается (netsurf a8507d0 требует css_computed_*_width_px, libcss 2d962e6 старая; обновить libcss и патч custom-properties); doom/chocolate-doom/SDL перелинковать; Qt QPA смотрит на старый сокет; буфер обмена пропадает с выходом программы-источника; WAYLAND_DISPLAY в сессии не задан; курсор чуть запаздывает; server/videod.c ещё не удалён; в Trusted не выложено; на железе не проверено; журнал пишет unclean shutdown после обычного reboot.
Грабли: cargo не замечает новую libvb.a (в userspace/Makefile добавлен touch main.rs).

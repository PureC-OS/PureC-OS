---
тип: заметка
тема: графика
статус: устарело
обновлено: 2026-11-17
суть: 'иконки, Пуск 2.1.0, анти-мигание videod, старые Настройки в git 81db676^, план окон'
раньше: project_userspace_v2
---
# Userspace v2

2026-11-16 пользователь: «полностью обновляем user space» — без верхней панели, нормальный Пуск, resize/свернуть/развернуть окна, иконки, Настройки как прототип (скриншоты «Settings PureC OS 1.2.29»: About, Network, Sound, Display, Appearance, Storage, Date & time, Power).

Обновление 2026-11-17: appear.ini теперь per-user (pc_config_path → ~/.config/purec/appear.ini, фолбэк /config) в Settings и desk_personal.

Сделано: иконки (18 Material Symbols, .icn 96x96 альфа-маски) в userspace/assets/icons + tools/gen_icons.py, ставятся в /usr/share/icons/purec; desktop: icons.rs, disp::draw_mask, Пуск с иконками/hover/Log out-Restart-Power off, громкость в трее (audio_panel_set_layout). userspace 2.1.0 пользователь поставил — «такое себе». videod: вместо градиента сплошной 0x11111B и удержание последнего кадра (hold 1.5 с) при старте и после закрытия последнего окна фона/обычного — до первого DAMAGE нового; собран, в ВМ не проверен.

Найдено: полные старые Настройки (свой рендер ui/gfx.c+ui.c, шрифт Noto+MDI font_data.h, 8 страниц) в git `81db676^:src/programs/settings` (26 файлов, 1.27 МБ), рисовали через удалённый pg_window_blit — переносить на libvb. Ядро ещё имеет SYS_DISPLAY_SET_MODE 281 (pc_display_set_mode_scale) — смена разрешения возможна, videod должен перемапить fb и сообщить клиентам.

Дальше: окна в videod (resize/maximize/minimize — нужен протокол RESIZE/SET_STATE/CONFIGURE с w,h; QPA mk/qt/qpa-purec → пересборка Qt), смена разрешения, порт Настроек. Связано: [[Видеосервер в userspace + libgui 2]], [[Qt GUI-приложения]], [[Пакетный менеджер pkg]].

**2026-11-16 позже (решения пользователя):** заголовки окон рисует САМО окно (CSD как Wayland), НЕ videod — пользователь резко поправил моё предложение SSD. Настройки — на C++/Qt, репо пользователя pablaofficeal/PureC-OS-Settings (сабмодуль programs/PureC-OS-Settings, он сам создал/переименовал каталог). Сделано: протокол v3 (RESIZE/RESIZED, SET_STATE, RESIZE_START, CURSOR, SET_MODE, SCREEN; CONFIGURE c,d=размер e=state), videod (без рамки для v3, курсоры генерирует ~/.cache/purec-vm/gen/cursors.py, Super+↑/↓), vb.c с откатом на v2, QPA-плагин (заголовок 34px, кнопки, двойной клик, края, resize буфера на месте), ядро SYS_DISPLAY_SET_MODE (svga, только владелец экрана), videod применяет /config/display.ini. Настройки 8 страниц, C-мост src/sysapi.c, хостовые снимки: ~/.cache/purec-vm/settings-host (fake_sysapi.c + shots.cpp, QT_QPA_PLATFORM=offscreen). Пакеты в Trusted: video-backend 1.1.0, userspace 2.1.1, qt-login 1.0.1, qt-terminal 1.0.2, settings 1.0.0. Хостовый clang обновился → при ошибке PCH удалить bin/qt-build/**/*.pch и пересобрать Qt целиком. В ВМ НИЧЕГО из этого не проверено.

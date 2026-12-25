---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-23
суть: 'Doom работает в ВМ и на железе, пакет doom в Trusted'
раньше: project_sdl2_doom
---
# SDL2 и Doom

SDL2 портирован (2026-10-29, пользователь подтвердил: заработало). Форк организации: github.com/PureC-OS/SDL, ветка purec-sdl2 (от upstream/SDL2, 2.33.0); main форка — это SDL3. Пуш в upstream отключён (`upstream` push=DISABLED). Порт: SDL/include/SDL_config_purec.h, SDL/src/video/purec (окно = PureGUI, блит pg_window_blit), SDL/src/timer/purec; сборка src/libsdl2/Makefile (`make sdl2`), тест sdltest. Ввод: сканкоды USB HID через SYS_KEY_EVENT_GET 323, колесо через mouse_state.wheel. Нет: звука (dummy), потоков, relative mouse, OpenGL, нескольких окон.

**Why:** цель — запускать Doom и другие SDL-программы. Пользователь разрешил править SDL/ напрямую (форк только организации, в апстрим не пойдёт); в SDL/CLAUDE.md просят не использовать ИИ для вклада в апстрим.

**How to apply:** Doom — через doomgeneric (ozkl/doomgeneric, GPL-2.0, без правил про ИИ; chocolate-doom тоже без правил). libc под него расширен (strcasecmp, sscanf, mkdir, atof, sys/types.h, strings.h, _exit): у doomgeneric осталось неопределённо только DG_Init/DG_DrawFrame/DG_SleepMs/DG_GetTicksMs/DG_GetKey/DG_SetWindowTitle. Порядок, выбранный пользователем: libc (готово) → мост (платформенный слой DG_*, звук через PureAudio) → форк doomgeneric в организацию. Нужен doom1.wad в образ.

**Прогресс 2026-10-29 (мост):** libaudio получил потоковый интерфейс pa_stream_open/pump/close (22050 Гц моно S16, опережение 4096 кадров, без потоков — pump вызывать чаще 40 мс). SDL-аудио драйвер SDL/src/audio/purec (качает колбэк из SDL_PumpEvents и SDL_Delay). Doom: платформенный слой лежит в основном репо src/doom/ (doomgeneric_purec.c, i_purecsound.c — SFX-микшер на 16 каналов, музыка пока заглушка; include/SDL_mixer.h пустая заглушка), src/doom/Makefile собирает из папки форка DOOM_REPO (по умолчанию ./doomgeneric) и пропускается, если её нет; `make doom`. Ждём: форк doomgeneric (папка в корне), doom1.wad в /usr/share/doom/doom1.wad (в манифест добавить). Не проверено живьём: SDL-аудио, Doom. Дальше: музыка (OPL-эмулятор), мышь, проверка на VirtualBox.

**Поворот 2026-10-29:** пользователь форкнул НЕ doomgeneric, а chocolate-doom (github.com/PureC-OS/chocolate-doom, папка ./chocolate-doom в корне, не отслеживается основным репо). Основной путь теперь Chocolate Doom на нашем SDL2: src/chocolate/Makefile (config.h свой, DISABLE_SDL2NET=1, textscreen целиком кроме txt_fileselect.c), SDL_mixer-прослойка src/libsdl2_mixer (каналы+панорама, MIX_CHANNEL_POST для OPL-музыки, Mix_HookMusic; файлы MIDI/Ogg не играет), бинарник bin/programs/chocolate-doom, манифест /usr/bin/doom. Нужен doom1.wad в /usr/share/doom/ (стандартный путь поиска IWAD). Путь doomgeneric (src/doom, цель `make doomgeneric`) остаётся запасным. В libc добавлены: dirent (opendir/readdir/closedir), fscanf/vfscanf, vprintf, putenv, fileno. Chocolate просит 44100 Гц стерео — SDL конвертирует в 22050 моно драйвера PureAudio. Не проверено живьём.

**2026-10-29 вечер:** ./freedoom/ в корне — это ИСХОДНИКИ Freedoom (не WAD). Готовый freedoom1.wad (v0.13.0, 28.8 МБ) лежит в assets/doom/, в манифестах как /usr/share/doom/freedoom1.wad; ISO собрана (335 МБ, initramfs 71 МБ). Первый запуск `doom` в ВМ дошёл до поиска IWAD (Z_Init, конфиг ок). Дальше ждём результат запуска с WAD; возможные проблемы: скорость программного масштабирования (fullscreen по умолчанию в chocolate), нагрузка OPL 44100 стерео, память под WAD в stdio.

2026-11-23: Doom (chocolate-doom + Freedoom) ПРОВЕРЕН в ВМ и на железе, работает; поставляется пакетом doom 1.1.0 из Trusted, есть в профиле Test-DIST.

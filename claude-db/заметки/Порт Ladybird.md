---
тип: заметка
тема: порты
статус: в работе
обновлено: 2026-12-27
суть: 'все библиотеки, кроме крупных, собраны и работают в ВМ (Skia тоже); HTTP/3 тоже; дальше вторая сборка FFmpeg, SDL3, ANGLE, Qt GUI, сам Ladybird'
---
# Порт Ladybird

2026-12-27 пользователь: «сразу давай нормально доделаем, что не хватает для Ladybird». Цель после него Firefox.

Рецепт: `mk/ladybird/deps.sh [имя ...]` в Test-DIST, исходники в `ports-src/` (в git не идут), результат в `bin/sysroot-dyn/usr`. Общие функции `mk/sysroot/port.sh`, CMake `mk/sysroot/toolchain-dyn.cmake`, meson `mk/sysroot/cross-dyn.ini.in`. Версии только из `vcpkg.json` Ladybird, ICU он требует ровно 78.3. Суммы сверены с vcpkg, кроме ICU (сверена с SHASUM512 проекта), expat и релизного архива libpsl.

Ladybird закреплён на `b118b540` (master 27 декабря): с ним сходятся версии всех собранных библиотек. `mk/ladybird/fetch.sh` берёт коммит из `versions.txt`. В этом master уже нет зависимостей `woff2`, `mimalloc`, `simdjson`, `libxml2`, `libtommath`. `cpptrace`, `libdwarf` и dbus для нас необязательны, Vulkan тоже.

Собрано 2026-12-27: Skia 148, zlib 1.4, ncurses 6.5, libedit, libyuv 1916, libvpx 1.16.0, nghttp3 1.19.0, ngtcp2 1.26.0, заголовки llvm-libc, pdf.js 6.5.438. curl пересобран с HTTP/3. Патчи Ladybird для Skia (18), curl (4) и nghttp2 (1) лежат в `mk/ladybird/patches`.

Проверка в ВМ: `skiatest` и `smalltest` в `~/lb` (`export LD_LIBRARY_PATH=$PWD`), суммы картинки и математики совпали с хостом. `https_http3` сначала падал: ядро не отдавало адрес отправителя в `recvmsg`. С новым ядром весь `smalltest` проходит. `SIGWINCH` при смене размера окна ещё не проверен.

Осталось:
1. Вторая сборка уже портированного FFmpeg 9.1: Ladybird ищет `libavcodec-ladybird`, `libavutil-ladybird`, `libswresample-ladybird` (`--build-suffix=-ladybird`) с dav1d, opus и vpx, в нашей сборке их нет. Версия и порт те же, флаги брать из его `portfile.cmake`.
2. SDL3 3.4.20: нужен свой драйвер, как в нашем SDL2.
3. ANGLE: в CMake обязателен, хотя GPU нет. Смотреть, можно ли выключить.
4. Qt 6 GUI динамический: сейчас статический и в госте не проверен. Нужны Widgets и Positioning, Ladybird требует не ниже 6.10.
5. Сам Ladybird: слово `purec` в AK, LibCore, IPC. Он просит Rust 1.98, у нас `std` 1.100.1. `AK/MathFunctions.cpp` уже собирается нашим компилятором.

Как искать исходники: baseline vcpkg `50148a28eff131ab790ec49383ac5d27ebb2ea59`. `versions/x-/имя.json` даёт `git-tree` версии, в нём `portfile.cmake` с REPO, REF и SHA512. Свои рецепты Ladybird (angle, skia, ffmpeg, curl, llvm-libc) лежат у него в `Meta/CMake/vcpkg/overlay-ports`, смотреть сначала туда. Skia: `google/skia` `e7c90ecca9444fe09598f1630ab7cee2c0ee027a`.

Тесты: `mk/ladybird/tests/texttest.cpp` и `deptest.cpp`, `mk/cxx/tests/shtest.cpp`. В госте запускать с `LD_LIBRARY_PATH` на папку с `.so`, путь только абсолютный.

Skia: `gn` лежит в `bin/host-tools` (пакет Arch, в систему не ставился). 18 патчей Ladybird склеены в `mk/ladybird/patches/skia-148.patch`. GL, X11, Vulkan и кодеки картинок выключены. `mk/ladybird/skia-config.cmake` даёт цель `unofficial::skia::skia`. Vulkan у Ladybird необязателен.

Грабли:
- `SIGWINCH` в libc без нового ядра опасен: пересобранный терминал шлёт его шеллу, а старое ядро по незнакомому сигналу завершает процесс. Сначала ядро, потом терминал.
- В госте нет `tar`, файлы качать по одному.
- Библиотеки, которые включают AVX без проверки OSXSAVE, падают с SIGILL: Opus, выключено `OPUS_X86_MAY_HAVE_AVX2=OFF`. Лечится AVX в ядре.
- meson передаёт пустой `-Wl,-rpath,`, он съедает следующий аргумент. Обёртка его выкидывает.
- `example.com` роутер отдаёт как NXDOMAIN, для проверок брать `kernel.org`.
- SQLite собран без WAL, а Ladybird его, возможно, захочет.

Связано: [[Порт FFmpeg]], [[Порт Rust]], [[Порт Qt 6.12.0]], [[Порт C++ стдлиб (libc++)]].

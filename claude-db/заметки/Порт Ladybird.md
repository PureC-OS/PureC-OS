---
тип: заметка
тема: порты
статус: в работе
обновлено: 2026-12-27
суть: 'libc++.so и 23 библиотеки проверены в ВМ; Skia 148 собрана, в ВМ не запускалась; дальше мелкие библиотеки, ANGLE, Qt GUI, сам Ladybird'
---
# Порт Ladybird

2026-12-27 пользователь: «сразу давай нормально доделаем, что не хватает для Ladybird». Цель после него Firefox.

Рецепт: `mk/ladybird/deps.sh [имя ...]` в Test-DIST, исходники в `ports-src/` (в git не идут), результат в `bin/sysroot-dyn/usr`. Общие функции `mk/sysroot/port.sh`, CMake `mk/sysroot/toolchain-dyn.cmake`, meson `mk/sysroot/cross-dyn.ini.in`. Версии только из `vcpkg.json` Ladybird, ICU он требует ровно 78.3. Суммы сверены с vcpkg, кроме ICU (сверена с SHASUM512 проекта), expat и релизного архива libpsl.

Осталось, от простого к сложному:
1. zlib 1.4 (сейчас 1.3.1), libedit, заголовки llvm-libc, libyuv. По `vcpkg.json` не хватает ещё libxml2, simdjson, libtommath, tiff, woff2, mimalloc, pdfjs, cpptrace с libdwarf.
2. nghttp3 и ngtcp2 для HTTP/3: в архиве GitHub нет сабмодулей (sfparse).
3. SDL3 3.4.20: нужен свой драйвер, как в нашем SDL2.
4. FFmpeg с их компонентами `libavcodec-ladybird`.
5. Skia 148: собрана (`deps.sh skia`), осталось прогнать `skiatest` в ВМ. Архив для гостя `bin/ports-build/skiatest/skia-vm.tar.gz`, эталон хоста рядом в `host.txt`.
6. ANGLE: в CMake обязателен, хотя GPU нет. Смотреть, можно ли выключить.
7. Qt 6 GUI динамический: сейчас статический и в госте не проверен. Нужны Widgets и Positioning.
8. Сам Ladybird: слово `purec` в AK, LibCore, IPC. Он просит Rust 1.98, у нас `std` 1.100.1.

Как искать исходники: baseline vcpkg `50148a28eff131ab790ec49383ac5d27ebb2ea59`. `versions/x-/имя.json` даёт `git-tree` версии, в нём `portfile.cmake` с REPO, REF и SHA512. Свои рецепты Ladybird (angle, skia, ffmpeg, curl, llvm-libc) лежат у него в `Meta/CMake/vcpkg/overlay-ports`, смотреть сначала туда. Skia: `google/skia` `e7c90ecca9444fe09598f1630ab7cee2c0ee027a` плюс 14 патчей vcpkg.

Тесты: `mk/ladybird/tests/texttest.cpp` и `deptest.cpp`, `mk/cxx/tests/shtest.cpp`. В госте запускать с `LD_LIBRARY_PATH` на папку с `.so`, путь только абсолютный.

Skia: `gn` лежит в `bin/host-tools` (пакет Arch, в систему не ставился). 14 патчей Ladybird склеены в `mk/ladybird/patches/skia-148.patch`. GL, X11, Vulkan и кодеки картинок выключены. `mk/ladybird/skia-config.cmake` даёт цель `unofficial::skia::skia`. Vulkan у Ladybird необязателен. Исходники Ladybird в `ladybird-src` на коммите из `versions.txt`, `fetch.sh` берёт свежий master, а не этот коммит.

Грабли:
- Библиотеки, которые включают AVX без проверки OSXSAVE, падают с SIGILL: Opus, выключено `OPUS_X86_MAY_HAVE_AVX2=OFF`. Лечится AVX в ядре.
- meson передаёт пустой `-Wl,-rpath,`, он съедает следующий аргумент. Обёртка его выкидывает.
- `example.com` роутер отдаёт как NXDOMAIN, для проверок брать `kernel.org`.
- SQLite собран без WAL, а Ladybird его, возможно, захочет.

Связано: [[Порт FFmpeg]], [[Порт Rust]], [[Порт Qt 6.12.0]], [[Порт C++ стдлиб (libc++)]].

---
тип: заметка
тема: порты
статус: в работе
обновлено: 2026-12-27
суть: 'фундамент готов: libc++.so и 23 библиотеки в bin/sysroot-dyn, проверены в ВМ; дальше Skia, ANGLE, Qt GUI, сам Ladybird'
---
# Порт Ladybird

2026-12-27 пользователь: «сразу давай нормально доделаем, что не хватает для Ladybird». Цель после него Firefox.

Рецепт: `mk/ladybird/deps.sh [имя ...]` в Test-DIST, исходники в `ports-src/` (в git не идут), результат в `bin/sysroot-dyn/usr`. Общие функции `mk/sysroot/port.sh`, CMake `mk/sysroot/toolchain-dyn.cmake`, meson `mk/sysroot/cross-dyn.ini.in`. Версии только из `vcpkg.json` Ladybird, ICU он требует ровно 78.3. Суммы сверены с vcpkg, кроме ICU (сверена с SHASUM512 проекта), expat и релизного архива libpsl.

Осталось, от простого к сложному:
1. zlib 1.4 (сейчас 1.3.1), libedit, заголовки llvm-libc, libyuv.
2. nghttp3 и ngtcp2 для HTTP/3: в архиве GitHub нет сабмодулей (sfparse).
3. SDL3 3.4.20: нужен свой драйвер, как в нашем SDL2.
4. FFmpeg с их компонентами `libavcodec-ladybird`.
5. Skia 148 (сборка через GN), только CPU.
6. ANGLE: в CMake обязателен, хотя GPU нет. Смотреть, можно ли выключить.
7. Qt 6 GUI динамический: сейчас статический и в госте не проверен. Нужны Widgets и Positioning.
8. Сам Ladybird: слово `purec` в AK, LibCore, IPC. Он просит Rust 1.98, у нас `std` 1.100.1.

Грабли:
- Библиотеки, которые включают AVX без проверки OSXSAVE, падают с SIGILL: Opus, выключено `OPUS_X86_MAY_HAVE_AVX2=OFF`. Лечится AVX в ядре.
- meson передаёт пустой `-Wl,-rpath,`, он съедает следующий аргумент. Обёртка его выкидывает.
- `example.com` роутер отдаёт как NXDOMAIN, для проверок брать `kernel.org`.
- SQLite собран без WAL, а Ladybird его, возможно, захочет.

Связано: [[Порт FFmpeg]], [[Порт Rust]], [[Порт Qt 6.12.0]], [[Порт C++ стдлиб (libc++)]].

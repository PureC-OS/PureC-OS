---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-08
суть: 'УСТАРЕЛО про статику, теперь .so (см. Порт Ladybird); host tools с хоста, host tools с хоста, bundled 3rdparty; файлы mk/qt и mk/sysroot, статус и следующий шаг'
раньше: project_qt6_port
---
# Порт Qt 6.12.0

Цель пользователя: Qt 6 (потом Ladybird). Qt 6.12.0 (совпадает с хостовым Arch qt6-base 6.12.0-3, оттуда берутся moc/rcc/uic через QT_HOST_PATH=/usr). Qt собирали СТАТИЧЕСКИ (тогда не было TLS в .so; **устарело**: TLS в .so есть с V2.1.0, Qt уже собран общими библиотеками под Ladybird, статику не предлагать), без ICU/OpenGL/D-Bus/glib. Свои freetype/harfbuzz/pcre2/zlib/libpng/libjpeg у Qt в src/3rdparty (флаги -qt-*, отдельные рецепты НЕ нужны). zlib/png/jpeg/expat/curl по рецепту mk/netsurf/Makefile уже собираются в bin/ns-stage (+.pc).

Файлы (2026-11-08): mk/sysroot/toolchain.cmake + mk/sysroot/cmake/Platform/PureC.cmake (clang --target=x86_64-unknown-elf, линковка напрямую x86_64-elf-ld со скриптом linker-userspace-cxx.ld, crt0.o, libc++/abi/unwind, libpurefs/libpurec, libgcc; UNIX TRUE; try_compile как STATIC_LIBRARY); tests/cmake + `make cmake-test` -> /usr/bin/cmaketest (проверено на хосте, в госте ждёт: должен печатать cmake-ok 17); mk/qt/{fetch.sh,patch.sh,configure.sh,mkspecs/purec-clang}: исходники в qt-src/qtbase (в .gitignore), patch.sh идемпотентно правит qtbase (PUREC в QtPlatformSupport/QtMkspecHelpers), configure.sh -> bin/qt-build, префикс bin/sysroot. libc++ собирать так: `CXX_THREADS=ON CXX_EXCEPTIONS=ON CXX_LOCALIZATION=ON CXX_WIDE_CHARACTERS=ON CXX_FILESYSTEM=ON CXX_RANDOM_DEVICE=ON sh mk/cxx/build.sh` (bin/cxx-stage).

Статус (обновлено 2026-11-08 вечером): QtCore И Concurrent СОБРАНЫ (bin/qt-build, установлены в bin/sysroot), tests/qt-core + `make qt-core-test` -> /usr/bin/qtcoretest слинкован (11 МБ), в манифесте, ISO в /tmp/vm/pc-test.iso; ПРОВЕРЕНО В ГОСТЕ 2026-11-08: qtcoretest 10/10, cmaketest cmake-ok 21, dltest-dyn 30/30, posixtest failures=0 (153 строки), vim+tcc+make в /root/work. Выключено пока: QProcess, QLibrary, QStorageInfo, Gui, Network, Xml, Sql, DBus. Ловушка: функции libc, ссылающиеся на символы compat.o, держать в posix_extra.c (иначе make не линкуется). Раньше: configure Qt Core проходит (exit 0, hardening-фичи выключены: intelcet, stack_protector, relro_now_linker, libcpp_hardening). Следующее: включить QtNetwork/QtXml, вернуть QProcess (нужны setsid/setuid/fchdir/forkfd), потом QtGui + QPA-плагин поверх PureGUI (pg_window_blit), шрифты, Widgets hello, потом Ladybird.

**How to apply:** продолжать с ошибок сборки Core; ВМ — только по правилам [[ВМ]]. Связано: [[POSIX-пробелы для Qt 6]], [[Порт C++ стдлиб (libc++)]].

Исправлено по дороге в libc (важно помнить): pthread_cond_timedwait теперь уважает CLOCK_MONOTONIC (бит в waiters), крутился QThread::wait. Динамические цели в src/programs/Makefile теперь в all при PUREC_DYNAMIC=1.

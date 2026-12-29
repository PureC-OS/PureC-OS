---
тип: заметка
тема: порты
статус: в работе
обновлено: 2026-12-21
суть: '2026-12-21 старт: mk/llvm/fetch.sh, clang+lld кросс через toolchain.cmake, cfg в /etc/clang; агент собирает'
раньше: project_llvm_port
---
# Порт LLVM 23.1.8

2026-12-21 (пн) пользователь: «погнали LLVM портировать», версия 23.1.8 (релиз 2026-12-15). Нужен в том числе для его языка PGT, который тоже использует Clang/LLVM как бэкенд ([[Язык PGT в ядре (идея)]]).

Сделано мной: `PureC-OS-Test-DIST/mk/llvm/fetch.sh` (sha256 3c29e3e3…6433, распаковывает только llvm/clang/lld/cmake/third-party без test/docs в `llvm/`, 309 МБ), `/llvm/` в .gitignore дистра.

Решения: порт живёт в дистре по образцу mk/gcc ([[Порт GCC-binutils-NASM]]); CMake с `mk/sysroot/toolchain.cmake` (платформа PureC); бэкенды X86;AArch64; статика; потоки LLVM пока OFF; клэнг в ОС без патчей драйвера: `CLANG_CONFIG_FILE_SYSTEM_DIR=/etc/clang`, строки cfg с `$` применяются только при линковке (Driver.cpp CfgOptionsTail). Сборка на хосте только nice 19, -j6, не параллельно с ВМ ([[Правила]]).

Сборку отдал фоновому агенту Sonnet без коммитов ([[Правила]]); результат проверять сам, потом в ВМ ([[Правила]]).

**How to apply:** при продолжении сначала смотреть mk/llvm/ и отчёт агента; в ВМ: clang --version → hello → C++ → сборка ядра clang'ом.

**Статус 2026-12-21 ~13:20:** собран (35 мин, -j12), пакет llvm 23.1.8-2 через mk/pkg/ports.py (исправлена рекурсия where()). В ВМ PureC-OS-Dev: clang/ld.lld/llvm-ar --version РАБОТАЮТ, `clang -c hello.c` РАБОТАЕТ. Грабли: cfg должен называться по ПОЛНОМУ триплету `x86_64-unknown-unknown-elf-clang.cfg`; библиотеки в cfg через -L/-l (libm в /usr/lib, не /lib); ядро резало exec >64 МБ (SPAWN_FILE_LIMIT удалён); InstalledDir пустой (getMainExecutable не работает в PureC). Блокеры линковки: lld без zlib (libc с сжатыми debug-секциями) → пересборка LLVM_ENABLE_ZLIB=FORCE_ON + LLVM_APPEND_VC_REV=OFF; execve из-под clang не находит 80 МБ непрерывной памяти (spawn_load_image pmm_allocate_contiguous под pmm_lock с cli, ошибка мапится в ENOENT) → агент переделывает на несмежные страницы. Ядро поднято до 2.3.0 в kconfig, changelog V2.3.0 дополнен. Сервер пакетов: python http.server 192.168.0.15:8099 из PureC-OS-Test-DIST/bin/llvm-pkg.

**2026-12-21 13:50 РАБОТАЕТ В ВМ:** `clang hello.c -o hello && ./hello` → «Hello from clang 23.1 inside PureC OS!» на ядре 2.3.0 + llvm 23.1.8-4. Последние фиксы: патч getMainExecutable (`__purec__` в ветку OpenBSD/Haiku, getprogpath по argv0+PATH; без него compile+link запускал cc1 как "" — clang выключает in-process cc1 при >1 задании), LLVM с zlib, execve через kvmap (несмежные страницы). C++ через clang++ (vector, string, sort, iostream, исключения) ПРОВЕРЕН в ВМ 13:58. Не проверено: потоки LLVM. Хвосты: demand paging exec (первый запуск clang ~4 с), process_spawn ещё на contiguous. Ничего не закоммичено (кроме того, что пользователь коммитил сам).

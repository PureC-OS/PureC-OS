---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-08
суть: 'libc++ собран и линкуется, что добавили в libc, не проверено в госте, план: TLS, потоки, исключения'
раньше: project_cxx_stdlib_port
---
# Порт C++ стдлиб (libc++)

Цель пользователя: фундамент C++ (потоки/TLS/исключения) под Qt6 и Ladybird; решил ПОРТИРОВАТЬ готовую стдлиб, не писать с нуля. Выбрана libc++ (LLVM runtimes: libc++, libc++abi; libunwind позже), а не libstdc++: конфигурируется флагами под «голую» libc, собирается clang'ом (хост clang 23.1.4, cmake, ninja), не зависит от версии кросс-GCC (локально 15.2.0, в CI 14.1.0).

Сделано (2026-11-08): mk/cxx/fetch.sh (sparse-клон llvmorg-23.1.4 в cxx-libs/, в .gitignore), mk/cxx/build.sh (флаги CXX_THREADS/EXCEPTIONS/LOCALIZATION/WIDE_CHARACTERS/FILESYSTEM/RANDOM_DEVICE, по умолчанию все OFF; результат bin/cxx-stage), mk/cxx/build-test.sh (собирает tests/cxx/hello.cpp в bin/cxx-test/hello), mk/cxx/add_extern_c.py (обернул 40 заголовков libc в extern "C"). В libc добавлены aligned_alloc/posix_memalign/memalign, lldiv, fenv.h+fenv.c, __dso_handle в crt0, запуск .init_array в crt0 (+.init_array/.fini_array в linker-userspace.ld, флаг __purec_init_array_done, ns_start.c его проверяет). Тесты: test-malloc, test-fenv (в make test, прошли и в ubuntu:24.04). libc++ собирается, hello.cpp компилируется и линкуется (459 КБ). `make programs` целиком пересобирается без ошибок.

ЗАПУЩЕНО В ВМ (2026-11-08): hello печатает «cxx hello: ok» и «global destructor ran», rc=0 (конструктор до main через .init_array, деструктор через __cxa_atexit, std::string/vector/map/unique_ptr/shared_ptr/function/optional/variant/виртуальные вызовы/aligned new работают). Доставка в ВМ: python http.server на LAN-IP хоста (192.168.0.15, ВМ была 192.168.0.34), сервер гасить сразу; терминал режет команду на ~256 символах. В CI libc++ не собирается (Ubuntu 24.04 даёт clang 18, для LLVM 23 нужен подходящий).

Дальше по плану: 1) TLS и потоки — СДЕЛАНО в коде 2026-11-08 (см. [[Потоки и TLS]]), осталось проверить в госте и включить CXX_THREADS; 2) исключения: libunwind, не отбрасывать .eh_frame в linker-userspace.ld, dl_iterate_phdr или __register_frame; 3) локали, iostream, wchar (нужны wctype.h, uchar.h, sched.h, semaphore.h, complex.h); 4) потом Qt6/LibJS (см. [[Порт make, статус]]).

**Why:** без C++-рантайма, TLS и потоков нельзя ни Qt6, ни Ladybird; это общий фундамент.
**How to apply:** новые возможности libc++ включать по одной переменной CXX_* после того, как libc их поддерживает; перед сборкой C++-кода использовать -fno-exceptions, пока нет libunwind. Связано: [[Self-host, мини-ядро]].

**Обновление (2026-11-08, ночь):** по просьбе пользователя сделаны пункты «исключения/RTTI» и «остальная libc++». Сборка: `CXX_THREADS=ON CXX_EXCEPTIONS=ON CXX_LOCALIZATION=ON CXX_WIDE_CHARACTERS=ON CXX_FILESYSTEM=ON CXX_RANDOM_DEVICE=ON sh mk/cxx/build.sh` (libunwind встроен в libc++abi.a; mk/cxx/patch.sh правит cxx-libs: __purec__ -> fuchsia-стиль локалей, rune table через __config_site.in). Тесты: `sh mk/cxx/build-test.sh` (except/threads/stdlib/hello, линкуются через linker-userspace-cxx.ld с --eh-frame-hdr). В libc добавлены wchar.c, locale.c, dl_iterate_phdr для статики, openat/fdopendir/statvfs и т.д. Всё линкуется; в госте запуск ждёт доставки по http+curl (ВМ была выключена). Не проверено: реальный throw/catch в госте, libunwind через .eh_frame в нашем ELF, iostream/cin, <filesystem> на нашей VFS (statvfs=ENOSYS, link=EPERM), UNICODE (uchar.h) выключен.

**ПРОВЕРЕНО В ВМ (2026-11-08, ночь):** except (throw/catch, RTTI, exception_ptr, bad_alloc, 20000 исключений) failures=0; threads (std::thread/mutex/condvar/async/future/thread_local/shared_mutex/call_once) failures=0; stdlib (iostream, sstream, wstring_convert, локали, fstream, <filesystem>, mt19937/random_device, chrono, regex, std::format) failures=0; hello ok. Найдено и исправлено в процессе: libunwind.a не устанавливался в stage (линкер брал распаковщик libgcc -> SIGILL), crt0 не настраивал TLS без .tdata (__cxa_get_globals -> SIGSEGV), fdopendir терял дескриптор (remove_all -> EBADF). Известные ограничения: VFS не удаляет открытый файл, statvfs=ENOSYS, link=EPERM, нет uchar.h/UNICODE, std::cin не проверялся. Доставка в ВМ: http.server на 192.168.0.15 + curl; ВМ часто перезапускается пользователем, /tmp пустеет.

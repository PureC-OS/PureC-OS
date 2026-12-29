---
тип: заметка
тема: ядро
статус: готово
обновлено: 2026-11-08
суть: 'eventfd/timerfd/epoll, unix-сокеты+SCM_RIGHTS, shm/MAP_SHARED, sigaltstack: сделано, не проверено в госте, что осталось'
раньше: project_posix_gaps
---
# POSIX-пробелы для Qt 6

Контекст: порт Qt 6 (потом Ladybird). План пользователя из 4 пунктов: 4 POSIX-пробелы, 5 модель памяти (СДЕЛАНА раньше: ленивый mmap, PROT_NONE, лимит 512 МиБ убран), 6 сборочная инфраструктура (sysroot, toolchain-файл cmake, pkg-config, zlib/freetype/harfbuzz/ICU/pcre2; Qt статически), 7 графика (QPA-плагин поверх PureGUI, шрифты, Skia soft, потом Widgets hello, потом Ladybird).

Сделано 2026-11-08 (пункт 4, собирается, хостовый test-vma проходит, В ГОСТЕ НЕ ЗАПУСКАЛОСЬ): eventfd/timerfd/epoll (380-386, src/kernel/ipc/evfd.c), socketpair + AF_UNIX stream + SCM_RIGHTS + sendmsg/recvmsg (387-389, src/kernel/ipc/unix.c), общая память shm/memfd/shm_open + MAP_SHARED (SYS_MMAP расширен fd/offset, 390-392, src/mm/shm.c, бит VMM_PAGE_SHARED=52, shm_tag в vma_entry), madvise DONTNEED (393), sigaltstack (394, поля в struct thread). Гостевые тесты: /usr/bin/posixtest (126 проверок), /bin/dltest-dyn + /lib/libdltest{,2}.so (только при `make PUREC_DYNAMIC=1`, 30 проверок). Запись в CHANGELOG вверху V1.2.29.

Не сделано: siginfo/ucontext в SA_SIGINFO (приходит NULL), SOCK_DGRAM/SEQPACKET и SCM_CREDENTIALS у unix, MAP_SHARED+PROT_WRITE поверх обычного файла (ENODEV), mremap общих областей, наследование sigaltstack через fork, TLS (PT_TLS) в динамических .so (загрузчик ld.c отвергает; план: __tls_get_addr в загрузчике, dtv в fs:8 = header_pad[0] у struct pthread, TPOFF в .so не поддерживать), madvise DONTNEED обнуляет file-copy маппинги libc.

**Why:** Qt 6 (QEventDispatcher, QLocalSocket, QSharedMemory, Wayland-подобный shm, crash-handlers) нужны именно эти примитивы.

**How to apply:** следующее — пункт 6 (sysroot/cmake toolchain/pkg-config/зависимости) или прогон posixtest/dltest-dyn в ВМ после пересборки ISO (ВМ была poweroff, без слова пользователя не стартовать). `make test-oom` падает давно (устарел под новую модель памяти: ждёт oom_user_process_limit_pages()==126976), я его не трогал. Внешний автокоммитер сам коммитит правки (git status чистый сразу после правок), мои коммиты не нужны. Связано: [[Загрузчик .so и libc]], [[Потоки и TLS]], [[Правила]], [[ВМ]].

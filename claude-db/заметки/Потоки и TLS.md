---
тип: заметка
тема: ядро
статус: готово
обновлено: 2026-11-08
суть: 'clone/futex/FS_BASE в ядре, pthread в libc, thrtest; не проверено в госте, ограничения'
раньше: project_threads_tls
---
# Потоки и TLS

Пользователь велел делать TLS = thread-local storage и многопоточность («риск, затронет планировщик, но похуй»). Сделано 2026-11-08 в рабочей папке, ветка Dev, НЕ закоммичено.

Ядро: struct thread получил fs_base, clear_child_tid, user_frame[22]; finish_switch в scheduler.c пишет MSR FS_BASE входящего пользовательского потока; user.asm больше не грузит fs (обнуляло базу). Syscall 375 THREAD_CREATE (struct kernel_thread_args), 376 THREAD_EXIT(unmap_addr, unmap_len), 377 FUTEX (op, uaddr, val, timeout в rsi; очередь в src/kernel/process/futex.c на спинлоке), 378 SET_FS_BASE, 379 GETTID. process: extra_threads/exit_group/exit_tid; exit, фатальный сигнал и execve убивают соседние потоки (process_stop_siblings_begin), чекпоинт process_thread_checkpoint вызывается из idt.c после syscall и в таймерном пути; signal_pending_current учитывает exit_group. Зомби: process_threads_stopped.

libc: src/libc/pthread.c (futex-мьютексы/cond/rwlock/once/key, pthread_create с mmap-стеком и TLS-блоком над ним), pthread_impl.h, sched.h, pthread.h переписан (типы изменились, пересобирать всё). TLS: .tdata/.tbss в linker-userspace.ld (PIE-скрипт linker-userspace-pie.ld и userspace-so.ld НЕ тронуты), crt0 вызывает __tls_init_main с weak-символами __tdata_start/__tdata_end/__tbss_end/__tls_align. malloc под рекурсивным локом, включается после первого pthread_create.

ПРОВЕРЕНО В ВМ (2026-11-08, 8 CPU): thrtest 12/12 PASS, 8 прогонов подряд без сбоев и зомби; memhog (src/programs/memhog: <mb> | fork n mb | threads n mb) под давлением памяти: потоки и fork работают, память после выхода возвращается полностью. Доставка в ВМ без пересборки ISO: python http.server на 192.168.0.15 + curl -o /tmp/memhog в терминале ВМ (tail/ls в госте нет).

OOM (найдено 2026-11-08): oom_victim_kill_one() нигде не вызывается, killer = oom_reap_zombie (только подчистка зомби). Реально работает только отказ в страницах (ENOMEM) при резерве ядра ~61 МиБ и потолке 512 МиБ на процесс (потоки делят его). Живые процессы не убиваются; предложено провести киллер при CRITICAL-давлении через SIGKILL жертвы.

Тест: src/programs/thrtest (/usr/bin/thrtest, в манифесте и Makefile). Хост: make test-malloc/test-fenv проходят. Ядро и все программы собираются. qemu в системе нестабилен (то есть, то нет), тесты гонять в ВМ VirtualBox через VBoxManage (пользователь разрешил).

Не сделано / ограничения: errno общий (план: errno через __errno_location с запасным глобалом), stdio без блокировок, TLS в .so/PIE (ld.c, PT_TLS), pthread_cancel/kill, TLB shootdown при COW для многопоточных, tid-ы не освобождаются при fork в многопоточном процессе, runtime_ticks процесса при выходе из не-главного потока. Дальше по плану libc++: включить CXX_THREADS в mk/cxx/build.sh, потом исключения (libunwind). См. [[Порт C++ стдлиб (libc++)]], [[Процессная модель]], [[ВМ]].

**Why:** фундамент под Qt6/Ladybird и std::thread.
**How to apply:** при новых правках потоков прогонять thrtest в ВМ несколько раз подряд; слабые места: exit-group (ожидание соседей), futex-гонки, FS_BASE при fork/exec.

**Продолжение (2026-11-08, вечер):** сделано в коде, в госте НЕ проверено: errno через __errno_location (потоковый), пофайловые рекурсивные локи stdio (stdio.c, обёртки *_nolock), pthread_getattr_np/sigmask/kill/mutex_timedlock, semaphore.h/sem_*, OOM-киллер подключён (oom_gate_kill_for в src/mm/oom/oom_gate.c, signal_send_kernel, process_oom_candidates; кулдаун 1,5 с; убивает только при CRITICAL). Новые тесты в thrtest (errno, stdio, semaphore, getattr_np). Готовый ISO с новым ядром: /tmp/oom.iso (не трогает ISO ВМ). ВАЖНО: пользователь сам работает в ВМ (запускал NetSurf), фокус не гарантирован — не печатать в ВМ вслепую, сначала скриншот/спросить. Для проверки OOM нужен перезапуск ВМ с новым ISO (только по слову пользователя), затем `memhog fork 5 480 25`: ожидается «KILLED by signal 9». Дальше по плану: исключения (libunwind), локали/iostream, POSIX-пробелы (epoll/eventfd/socketpair/SCM_RIGHTS/shared mmap), demand paging.

**ПРОВЕРЕНО В ВМ (2026-11-08, 16:35):** thrtest 16/16 PASS (errno, stdio, semaphore, getattr_np включительно). OOM-киллер работает: `memhog fork 5 480 25` -> «child 9: KILLED by signal 9», остальные получили отказ или добежали, память вернулась. Первая версия не срабатывала: отказ шёл при LOW-давлении (запросы >4 страниц), до CRITICAL не доходило; исправлено: перед убийством вытеснение в swap (vmm_swap_reclaim) и убийство при любом глобальном отказе. Пользователь сам пересобирает/перезапускает ВМ; reset ВМ после make iso он одобрил («давай погнал»).

**Модель памяти (2026-11-08, вечер):** пользователь велел переделать память с самого сложного. Сделано в коде, в госте НЕ проверено: ленивый mmap на VMA (src/kernel/process/vma.c, тест make test-vma проходит), process_handle_lazy_fault в process.c (вызов из idt.c перед стековым), vmm_map_zero_page в vmm.c, populate в process_user_buffer, oom_gate_try_charge_user_quiet, потолок 512 МиБ на процесс убран, fork клонирует VMA, exec/node_free уничтожают. brk-куча всё ещё eager. Тест: /usr/bin/memtest. ISO для проверки: /tmp/mem.iso (ВМ была в poweroff). Автоклассификатор заблокировал `VBoxManage controlvm reset` в этот раз: перезапуск ВМ/подмену ISO теперь нужно просить у пользователя явно, не пытаться обходить. Дальше: проверить memtest/memhog в госте, потом исключения (libunwind), lazy brk-куча.

**ПРОВЕРЕНО В ВМ (2026-11-08, 18:07):** ленивый mmap: memtest 22/22 PASS, thrtest 16/16 PASS. Стресс memhog fork 5 480 показал дефект: убитые процессы оставались зомби с занятой памятью до waitpid родителя (адресное пространство освобождалось только в process_reap). Исправлено: process_release_memory в process_terminate (освобождение при выходе). ISO пересобран 18:10 (первый make iso упал, второй прошёл), ждёт перезапуска ВМ пользователем и повтора memhog fork 5 480 20. Пользователь сам перезапускает ВМ (reset с моей стороны автоклассификатор блокирует).

**ПАМЯТЬ ЗАКРЫТА (2026-11-08, 17:25 по ВМ, ВМ 3 ГиБ):** на новом ядре проверено: fork 6x700 МиБ -> 3 выжили, 3 убиты SIGKILL (никаких SIGSEGV), одиночный memhog 6000 -> убит на 2560 МиБ (status 137), threads 8x600 -> процесс убит целиком (8 потоков), память после каждого теста возвращается полностью, зомби нет, система отзывается. journalctl -b -g oom показывает «oom: pid=… starved, kill victim …» и «oom: pid=… got no page …, killed». Не сделано: ленивая brk-куча, per-VMA аккаунтинг COW при fork, лимит процесса убран (одиночный процесс может убить себя). Следующий этап плана: исключения (libunwind, .eh_frame, libc++abi).

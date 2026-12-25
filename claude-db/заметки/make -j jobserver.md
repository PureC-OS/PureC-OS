---
тип: заметка
тема: порты
статус: в работе
обновлено: 2026-12-23
суть: '2026-12-21 РАБОТАЕТ в ВМ, -j5 втрое быстрее (9→3 с) после правки execve и memcpy; хвосты внутри'
раньше: project_make_jobserver
---
# make -j jobserver

2026-12-21: GNU make с MAKE_JOBSERVER (pipe, без pselect), ПРОВЕРЕНО в ВМ PureC-OS-Dev (5 CPU): 20×400 заданий без ошибок, make собирает сам себя через gcc внутри ОС.
Починено: waitpid(WNOHANG) в ядре возвращал 0 для завершающегося потомка (потерянный SIGCHLD); гонка job_rfd в gnumake/src/posixos.c.

**Замер (serial-лог):** -j1 и -j5 по 9 с. cc1 fork→exec ~100 мс всегда, exec→exit 111 мс при -j1 и 700–800 мс при -j5. Причина: process_execve держит process_mutex на всё чтение и построение образа.
**How to apply:** следующий шаг — не держать process_mutex во время spawn_load_image/build_user_image, потом demand paging exec из page cache. Важно и для порта Rust (Rust отложен пользователем ради make -j).
Тест в госте: пакет make-src → /usr/src/gm (jobtest/ + Makefile), нужен TMPDIR=/tmp и свежий libc-dev. ВМ на NAT: хост = 10.0.2.2, http.server на 127.0.0.1:8099. Alt+Tab (38 0f 8f b8) переключает окна. Связано: [[Порт make, статус]], [[ВМ]].

**2026-12-21 ~22:50, СДЕЛАНО, в ВМ НЕ ПРОВЕРЕНО:** execve грузит образ без process_mutex (exec_build_layout), memcpy/memmove/memset в src/arch/x86_64/mem.asm (rep movsb). QEMU TCG до getty ок. Пакет ядра лежит в PureC-OS-Test-DIST/bin/make-pkg. Следом: поставить, замерить -j1/-j5; если мало — vfs_mutex (чтение exec кусками по 1 МиБ, нечестный мьютекс) и vmm_lock (kvmap_free с shootdown каждые 64 страницы), потом demand paging.
QEMU рядом с VirtualBox: только `-accel tcg -cpu max,-monitor` (KVM занят, а TCG даёт #GP на mwait с ECX=1, это не баг ядра).

**2026-12-21 23:00 ПРОВЕРЕНО В ВМ:** -j1 9→6 с, -j5 9→3 с, стресс 20×400 51→29 с, без падений. Остаток: cc1 при -j5 ещё 235 мс против 80 мс при -j1 (замки, вероятно vfs_mutex/vmm_lock/process_mutex в fork, не измерено); мелкие задания грузят CPU лишь частично. Зашитая версия 2.2.0 в procfs/vfs_backends/klog УЖЕ исправлена (проверено 2026-12-23), берётся kernel_version из kconfig.

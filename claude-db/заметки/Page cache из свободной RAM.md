---
тип: заметка
тема: ядро
статус: готово
обновлено: 2026-12-04
суть: 'этап 1 ПРОВЕРЕН в ВМ 2026-12-04: сборка ядра ~13x быстрее; ABBA vfs↔process в procfs починен; инструменты дампа ВМ'
раньше: project_page_cache
---
# Page cache из свободной RAM

2026-12-03 пользователь попросил (не первый раз): ядро забирает свободную RAM под кэш и отдаёт страницы аллокатору, когда нужно userspace. Повод: самосборка ядра в ВМ ~12+ мин (заголовки gcc не влезают в bcache 16 МиБ). Остановились на плане, пользователь ушёл спать — НЕ начинать без его «да».

Разведка (факты): pmm.c — битмап, first-fit, memset на каждую страницу, нет struct page (только uint16 frame_refs), при нехватке возвращает 0 без reclaim. bcache.c — 16 МиБ (BCACHE_POOL_BYTES), 16 чанков по 1 МиБ contiguous, статические массивы на 16384 записи, hash+LRU по номеру блока, memcpy in/out (указатели не отдаются → выкидывать легко), bcache_mutex внутри vfs_mutex, IO под ними. Шринкеры: oom_reclaim_register (16 слотов), зовутся ТОЛЬКО из oom_gate_try_charge_user (user-аллокации) перед swap/kill; ядро reclaim не зовёт. oom_pressure/MemFree по сырому pmm_free_bytes. pmm_lock irqsave, pmm зовут из IRQ/драйверов/slab. Нет file mmap, FAT32/tmpfs без кэша, /proc/meminfo без Cached/MemAvailable.

План этапа 1 (предложен): динамический bcache по страницам без лимита; счётчик cache_pages и «доступно = free + чистый кэш» для oom_pressure/kill и meminfo (Cached, MemAvailable); водяные знаки (рост пока free > ~2 резерва OOM, фоновый shrink в ext2-writeback ниже low); прямой reclaim в slow path pmm ПОСЛЕ pmm_lock, только из sleepable-контекста, bcache_mutex через trylock; грязные не трогать в reclaim, dirty-лимит ~10% RAM; pmm_allocate_page_nozero. Этап 2: кэш по (inode,offset)+readahead, file mmap, FAT32, списки свободных страниц в PMM, дробление vfs_mutex.
Открытые вопросы к пользователю: потолок кэша (предложил: вся свободная минус водяной знак), делает субагент в фоне или я сам.
Связано: [[Буферный пул ext2]], [[Все syscalls на CPU0 (BKL)]], [[Порт GCC-binutils-NASM]].

**2026-12-04 ЭТАП 1 НАПИСАН (субагент), пользователь закоммитил сам: ed245e4 + 69e8256.** make kernel rc=0, nm -u 0. pmm: _nozero, cache-счётчики, pmm_available_bytes, водяные знаки min=R/low=1.5R/high=2R (R=total/32, 8..64 МиБ), reclaim-хук (батч 32..256, retry 1 раз, после — добор до min). bcache: страница = 4096/bs слотов, дескрипторы kmalloc, хэш с 1024 и удвоением, dirty-список merge sort, dirty-лимит 10% RAM. mutex_trylock (падает и если держит сам поток). arch_in_irq — per-CPU счётчик в idt.c. Факт: syscalls идут с IF=0 всё время (SFMASK), поэтому «IF включён» нельзя использовать как признак sleepable. В ВМ НЕ проверено. Тест-план: строка klog «ext2: page cache on…», cat больших файлов дважды + /proc/meminfo Cached/MemAvailable, gcc-сборка ядра в ОС, malloc-давление без OOM-kill, запись+sync+перезагрузка, второй ext2 (reset/bind), kswapd не свопит.

**2026-12-04 ПРОВЕРЕНО В ВМ:** «ext2: page cache on, block 1024 bytes» (диск ВМ — ext2 с блоком 1 КиБ!). Сборка ядра в ОС: 179 из 204 C-файлов за 49 с (вчера ~705 с на ~204 → ~13x быстрее), с открытым System Monitor без зависания. Остались poll overshoot до ~2 с в начале сборки (планировщик). Зависание ДО фикса было не из-за кэша: ABBA vfs_mutex (procfs под vfs_open) ↔ process_mutex (execve→vfs_get_perm); фикс: process_lock_try/process_unlock, procfs берёт процессные данные только через trylock (снимок/нет данных), клэмп до 128. Диагностика зависаний: VBoxManage debugvm getregisters (все CPU в scheduler_idle_loop = все ждут), dumpvmcore в ~/.cache (не в /tmp — квота), ~/.cache/purec-vm/tools/{core.py,threads.py} читают owner мьютексов и стеки потоков. sync после pkg -U, похоже, не завершился ~100 с — не разобрано.

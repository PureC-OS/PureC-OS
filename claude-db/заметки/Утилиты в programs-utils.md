---
тип: заметка
тема: система
статус: готово
обновлено: 2026-11-12
суть: 'каждая в своей папке utils/<имя>/, lib/ общий код, man в assets/man, regex в libc; ПРОВЕРЕНО в ВМ, список багов внутри'
раньше: project_utils
---
# Утилиты в programs-utils

2026-11-12: все мелкие команды перенесены в `src/programs/utils/<имя>/<имя>.c`. Каждая утилита в СВОЕЙ папке; пользователь ругался, когда я складывал файлы прямо в корень `utils/`. Общий код лежит в `utils/lib/` (common, pager, fileops), тестовые программы в `utils/test/`. Пользователь сам переносил папки параллельно со мной и коммитил по ходу.

Сборка: список `UTILS` в `src/programs/Makefile` + `define UTIL_RULE`/eval; hosted (crt0 + libc), линковка `ld -S`. Манифест: `/bin/<имя>`, синонимы (egrep, more, apropos, poweroff…) идут копиями того же модуля. `box` удалён.

man-страницы: `assets/man/ИМЯ.РАЗДЕЛ`, формат «строка с нулевого столбца — заголовок», `**жирный**`, `__подчёркнутый__`. Пейджер (`utils/lib/pager.c`) читает клавиши с fd 0 или 2.

libc: настоящий regex (`src/libc/regex.c`, тест на хосте прошёл); `statvfs` через `pc_ext2_super`. SYS_PANIC_TEST удалён по просьбе пользователя.

**Why:** пользователь хочет нормальные стандартные утилиты и `man` для каждой команды.
**Проверено в ВМ 2026-11-12:** ls/ls -l/-la, grep -c, seq/sort/head/tr, rev/wc, id/whoami, df, free, uptime/date, ps, diff (unified), cmp, xxd, stat, find, tree, which, man работают. Найдено: stat показывает inode как FNV-хеш пути (libc fill_identity, ядро не отдаёт номер inode в file_stat_ex), у /bin/* права 0644 без x, login (pid 2, ppid 0) висит зомби навсегда, init-input жрёт CPU (~4%, время растёт), ps показывает READY как «S».

**How to apply:** новые утилиты класть в `utils/<имя>/<имя>.c`, добавлять в `UTILS`, в манифест и в `assets/man`. Не проверено в ВМ. Связано: [[Новый терминал + pty]].

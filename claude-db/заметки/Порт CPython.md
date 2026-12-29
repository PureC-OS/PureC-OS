---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-12-09
суть: 'python 3.14.10 + sqlite 3.55.0 В TRUSTED 2026-12-09, ядро самособирается с ними; дальше libm, динамика, zlib/ssl/pip'
раньше: project_cpython_port
---
# Порт CPython

2026-12-05, после релиза V2.1.0, пользователь назвал порт CPython следующим крупным делом наряду с планировщиком (этап 2/3) и ФС по экземплярам. Пользователь ожидает, что CPython будет тяжелее GCC: интерпретатор активно ест память. Ещё не начат, порядок задач не выбран.

**Why:** кроме самого Python, он закрывает self-host: шаги сборки ядра `mk/ksyms.py` и `mk/syscalltbl.py` (и build_db.py) требуют python3 внутри ОС, сейчас их обходят вручную (см. [[Порт GCC-binutils-NASM]]).
**How to apply:** при старте — кросс-сборка с хостовым python той же версии, статикой как остальные порты (mk/<порт>, пакет в ports.py, выкладка в Trusted по [[Правила]]). Проверять в ВМ по [[Правила]].

**2026-12-09, шаг 1 СДЕЛАН и ПРОВЕРЕН в ВМ:** CPython v3.14.10 (как хостовый python3.14), апстрим без форка: клон в /cpython (.gitignore), mk/cpython/{fetch.sh,config.site,Makefile}. Статика: `--host=x86_64-pc-linux-musl` (иначе configure: cross build not supported), MODULE_BUILDTYPE=static, PKG_CONFIG=/bin/false (иначе тянет хостовые zlib/ffi/zstd), --with-libm=no, CC=mk/cross/x86_64-purec-gcc. 82 встроенных модуля; нет zlib, _ssl/_hashlib, _ctypes, bz2, lzma, readline, sqlite, curses, uuid, grp, _multiprocessing. sys.platform = linux.
Правки libc (Core-Programs): syslog facilities/LOG_MASK/LOG_UPTO/setlogmask, struct flock + F_GETLK/SETLK(W) (замков в ядре нет: no-op), AT_EACCESS/AT_SYMLINK_FOLLOW, WSTOPSIG, RLIM_NLIMITS, clock_getres (1 мс), убраны POSIX_SPAWN_SETSCHED*; пустые libm/pthread/dl/rt/util.a в bin/lib (как в musl). Обёртка x86_64-purec-gcc получила -L$bin/lib.
Доставка в ВМ: HTTP-сервер на хосте (bin/cpython-serve, py.cfg + smoke.py) + `sudo curl -K py.cfg` прямо в /usr (пароль sudo 0, test в wheel; sudo теперь КЭШИРУЕТ пароль), chmod 755, ln -s python3.14 /usr/bin/python3. НЕ ставить в ~ и не писать портянки -c, проверка через smoke.py. Сервер на 0.0.0.0 автоблокировка не даёт — пусть поднимает пользователь. В VBox 7 NAT 10.0.2.2→127.0.0.1 ЗАКРЫТ (LocalhostReachable off): слушать 0.0.0.0, гость ходит на LAN-IP хоста (пользователь разрешил). tar в госте нет. Проверено: sys.version, json/re/math/datetime/decimal/hashlib(sha256 = хост)/threading/os.
Дальше по плану пользователя: нормальная libm, потом динамика (libpython.so, модули .so), зависимости.
**2026-12-09 вечер: ВЫЛОЖЕНО в Trusted** (27cd213): python 3.14.10-1 (дерево из `make -C mk/cpython pkgroot` → bin/cpython-pkg, ссылки python3/python) и sqlite 3.55.0-1 (mk/sqlite, SQLite 3.55.0, _sqlite3 встроен в python). ports.py умеет "links". Основной репо: c82074b в Dev. В госте PureC-OS-Dev python3/sqlite3 стоят руками в /usr (не из pkg) — при pkg -S возможен конфликт файлов.

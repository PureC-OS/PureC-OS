---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-08
суть: 'make работает в ВМ, box/utimes, грабли тестов, что осталось'
раньше: project_make_port_status
---
# Порт make, статус

2026-11-08: GNU make 4.4.1 РАБОТАЕТ в ВМ. Проверено: рецепты через sh -c, шаблонные правила, $(shell), $^ $@ $<, export PATH, пересборка по mtime, -n, -j2 (последовательно, jobserver выключен), clean, -k, коды ошибок; полный цикл Vim -> make -> tcc -> запуск (fib) прошёл, правка в Vim пересобирается.

Починено в этот день: (1) process_execve читал user-указатель path после смены адресного пространства (Page Fault на первом make) — теперь берёт имя из resolved; (2) нет utimes: добавлены set_times в vfs_fs_ops (tmpfs, ext2), vfs_utimes, SYS_UTIMES 374, libc utime/utimes/utimensat/futimens, touch переписан (несколько файлов, -c); (3) нет POSIX-утилит: src/programs/box/main.c (multi-call по argv[0]): cp mv mkdir(-p) rmdir chmod install basename dirname head tail wc tee cmp env uname; в assets/manifest.txt как /usr/bin/box + имена, /bin/mkdir теперь box. Проверено на хосте с ASan и в ВМ. В ISO box попадёт только после пересборки (ISO пользователя был собран раньше правки манифеста).

Не сделано: grep/sed/tr/sort/cut/expr/date (для grep/sed нужен свой regex, regcomp в libc заглушка); jobserver. true/false/sleep уже добавлены в box (make запускает простые команды без шелла, поэтому нужны исполняемые). Пользователь коммитит сам, к 2026-11-08 всё из этого файла уже в коммитах Dev.

**Why:** цель пользователя — доказать self-host и повседневный toolchain внутри ОС (TCC самосборка, make, Vim).
**How to apply:** продолжать со второй партии утилит (grep/sed и regex-движок). Грабли тестирования в ВМ: терминал режет команду на ~256 символах — длинные файлы писать в Vim (:set paste, i, строки + Enter, Esc, :wq), printf в терминале пользователь запретил; export PATH в терминале до sh -c не доходит, использовать полные пути или export PATH в Makefile; ВМ в режиме моста (IP смотреть в Settings, был 192.168.0.33), доставка файлов: python http.server на LAN-IP хоста (был 192.168.0.15) — пользователь разрешил, 10.0.2.2 в мосту недоступен; сервер сразу гасить после скачивания. Связано: [[Процессная модель]], [[ВМ]], [[Самосборка TCC в ОС]].

**Релиз V1.2.28 / CI (2026-11-08):** пользователь выбрал ПЕРЕПРИВЯЗАТЬ тег V1.2.28 (теги V1.2.28/V1.2.29 — автотеги старого CI по номеру запуска от 14.10; на удалённом они есть) и полный CI с выпуском артефактов. Сделано: .github/workflows/ci.yml (host-tests, panic-qr, build-iso, qemu smoke/network/panic/toolchain, release по тегу V*, заметки из блока CHANGELOG), скрипты тулчейна из ветки copilot/fix-failing-github-actions-job, mk/fetch-gnumake.sh (gnumake/ не под git), .gitmodules дополнен 8 записями, тесты починены (procfs, tcp, wolfcrypt), добавлены test-box, tests/guest/selftest.sh + tests/qemu_toolchain_test.py. make test зелёный. Пользователь убрал Dev из push-триггеров (коммит 6aa45cd): CI стартует на PR в main. НЕ сделано/не проверено: CI на GitHub ни разу не запускался; гостевой selftest через QEMU не гонялся (только хост под нашим sh); Dev и main разошлись (в main 12 merge-коммитов, в т.ч. e195e4c «Delete .github directory» — возможен конфликт); перепривязку тега (удаление удалённого V1.2.28 и пуш) делать ТОЛЬКО после явного слова пользователя. Коммитит пользователь сам, ничего не коммитить.

**Первый запуск CI на GitHub (2026-11-08, ветка main):** host-tests упал только на test-libm: тест брал эталоном fmax/fmin хостовой glibc, а знак нуля там зависит от версии (раннер Ubuntu 24.04: GCC 13.3, glibc 2.39; у пользователя Arch, glibc 2.44). Исправлен тест (tests/libm_test.c, нули без знака), libm не менялся. Раннер воспроизводится локально: `docker run --rm -v "$PWD":/src:ro --tmpfs /src/bin:exec,size=2g -w /src ubuntu:24.04 bash -c 'apt-get update -qq && apt-get install -y -qq build-essential >/dev/null && make test'` (BIN_DIR из командной строки не работает, поэтому tmpfs поверх bin). В контейнере make test, проверка скриптов (dash) и QR-декодирование прошли. Ещё не проверено в CI: build-iso и все QEMU-джобы. Шум в логе: 40 предупреждений «XFREE redefined» в хост-сборке wolfSSL (user_settings_host.h:55 против types.h:868) и предупреждение GitHub про Node 20 у actions/checkout@v4.

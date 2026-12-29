---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-14
суть: 'git clone https РАБОТАЕТ в ВМ; mk/git, грабли, исправленные POSIX-дыры'
раньше: project_git_port
---
# Порт git

2026-11-14: git (исходники в git/, master v2.56.1+, клонировал пользователь; /git/ в .gitignore) собран: `make -C mk/git` → bin/programs/git и git-remote-http (≈4 МБ каждый). В манифесте /usr/bin/git, /usr/libexec/git-core/{git,git-remote-http,git-remote-https}, флаг 0 (необязательный, top-level make git не собирает). В ВМ НЕ проверено.

Флаги: NO_RUST (git теперь по умолчанию с Rust), NO_PERL/PYTHON/TCLTK/GETTEXT/ICONV/OPENSSL/EXPAT/PTHREADS/MMAP/IPV6/UNIX_SOCKETS, NO_REGEX (свой regex git с REG_STARTEND), uname_S=PureC, SKIP_DASHED_BUILT_INS. Линковка через gcc -nostdlib -T linker-userspace.ld crt0 + libcurl/libwolf/libz из bin/ns-stage (нужна сборка NetSurf deps).
Грабли: (1) заголовки libc только через -isystem, иначе наш regex.h перекрывает compat/regex; (2) git собирает предкомпилированный tools/precompiled.h.gch и -MMD не видит -isystem заголовков → после правок libc старые ошибки; отключено NO_PRECOMPILED_HEADER. В libc добавлено: memmem, sigfillset, NSIG, setsid/getsid/getpgid, getpass, itimerval+setitimer (заглушка), EOVERFLOW, SCN*MAX.
Дальше: проверить в ВМ git init/add/commit/log, затем git clone https; SSH нет.

2026-11-14 ПРОВЕРЕНО в ВМ: `sudo git clone https://github.com/pablaofficeal/MY-Portfolio` прошёл целиком (423 объекта, дельты, прогресс виден). По дороге исправлены в системе: /dev права (devfs get_meta, null/zero/… 0666), fstat без битов прав (git ставил config.lock 0000), fclose(stdout) → EINVAL, rename (SYS_RENAME_PATH 409, vfs_rename_path: замена цели и перенос между папками), бит x: файлы вне /etc отдаются из initramfs поверх ext2-корня, права теперь оттуда же (overlay_file_meta в vfs.c, ELF/#! → 0755). Git собран с OBJECT_CREATION_USES_RENAMES (link() — заглушка EPERM), шаблоны в /usr/share/git-core/templates. Корень в ВМ — ext2 /dev/sda, программы вне /etc читаются из initramfs. Дальше: clone без sudo, log/status, commit, push с токеном.
2026-11-14 вечер: с буферным пулом ext2 клон PureC-OS 254 МиБ — ~5 мин (было ~2 ч 50 мин), приём 700–900 КиБ/с; curl в файл быстрый, значит тормозит сам git. Пересобран с pthreads (убран NO_PTHREADS), -O2 (filter-out -O1), с mmap (убран NO_MMAP); .NOTPARALLEL в mk/git (иначе -j портит libgit.a). В ВМ НЕ проверено — первая большая нагрузка на pthreads/mmap в госте.

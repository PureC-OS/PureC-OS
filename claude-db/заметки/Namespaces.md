---
тип: заметка
тема: ядро
статус: в работе
обновлено: 2026-12-07
суть: 'как в Linux; шаги 0-1 (nsproxy+UTS) ПРОВЕРЕНЫ в ВМ 2026-11-27; очередь: TCP recv, libc getcwd, errno ФС'
раньше: project_namespaces
---
# Namespaces

2026-11-27 пользователь выбрал namespaces как в Linux. Флаги CLONE_NEW* со значениями Linux, /proc/<pid>/ns/<type> с readlink "uts:[id]", утилиты unshare/nsenter в Core-Programs. Пока нет capabilities, право = euid 0.
Шаги: 0 каркас (src/kernel/ns/, struct nsproxy с refcount в struct process) + 1 UTS (uname/sethostname/setdomainname, hostname из /etc/hostname в init uts ns) — ПРОВЕРЕНО в ВМ 2026-11-27 (unshare -u, hostname внутри/снаружи, nsenter, EPERM для обычного юзера, -m "not supported yet"); Trusted net-tools/coreutils ещё старые (hostname без sethostname). Баг sh: для `cmd &` лишняя подоболочка, $! = её pid. Дальше 2 mount (заодно убрать VFS_MOUNT_MAX 16), 3 PID, потом IPC, net, user (вместе с capabilities).
Очередь после namespaces (из трассы git clone 2026-11-26): TCP recv отдаёт по сегменту 1370 Б (надо всё накопленное), libc getcwd перед каждым относительным путём и fd_stat+fd_path после каждого open, readlink на файле даёт ESRCH и unlink каталога EBADF (утечка внутренних кодов ФС).

**2026-12-07:** mount ns с экземплярами ФС ПРОВЕРЕН в ВМ. Следующее по плану пользователя: cgroups и доделать остальные namespaces (PID, IPC, net, user) — нужно Podman ([[Linux ABI, два пути]]).
**How to apply:** новые пространства добавлять в nsproxy, номера syscalls только в конец .tbl. Связано: [[Вход syscall-sysret и таблица]], [[sudo как в Linux]].

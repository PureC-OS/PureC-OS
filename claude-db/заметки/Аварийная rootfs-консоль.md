---
тип: заметка
тема: ядро
статус: в работе
обновлено: 2026-12-16
суть: '2026-12-16 ПРОВЕРЕНА в ВМ; доделать скролл PgUp/PgDn, ввод, восстановление'
раньше: project_emergency_shell
---
# Аварийная rootfs-консоль

Сделано 2026-12-16 (не закоммичено): src/fs/vfs/rootfs.c (причины: bad-root-parameter, no-disks, no-filesystem-driver, uuid-not-found, mount-failed, no-init) + /proc/rootfs; init.c запускает PID 1 = /sbin/emergency, если root=UUID= задан и корень не поднялся; syscall 240 root_retry(uuid) (rescan USB, повтор монтирования, switch_root); монтирование корня в syscall.c вынесено в root_mount_and_switch()/syscall_root_retry(). Core-Programs emergency/main.c: свой интерпретатор + встроенные help/status/continue|exit/root UUID/rescan/run/cd/pwd/echo/dmesg + апплеты ls cat mount umount blkid fdisk mkinitcpio reboot poweroff (утилиты вкомпилированы с -Dmain=X_main, запуск в fork). mkinitcpio кладёт sbin/emergency и mnt/ в initramfs.

ПРОВЕРЕНО в ВМ PureC-OS-Dev 2026-12-16: обрезанный UUID в Limine → «rootfs: failed to mount UUID=…: bad-root-parameter» → PID 1 emergency, команды работают; с нормальным UUID грузится как обычно.

Пользователь: «аварийную оболочку надо доделать». Замечено: нет скролла PgUp/PgDn на консоли (vtcon) — «непорядок, надо пофиксить». Связано: [[Новая паника, postmortem + мини-ядро]], [[UUID ext2 и root=UUID=]].

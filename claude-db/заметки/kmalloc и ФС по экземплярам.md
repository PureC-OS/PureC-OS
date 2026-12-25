---
тип: заметка
тема: файловые системы
статус: готово
обновлено: 2026-12-07
суть: 'ФС по экземплярам ГОТОВЫ и ПРОВЕРЕНЫ в ВМ 2026-12-07 (ext2/fat32/tmpfs, mount ns); хвосты внутри'
раньше: project_kmalloc_fs_instances
---
# kmalloc и ФС по экземплярам

2026-12-02: до этого в ядре не было общей кучи, только pmm и маленький oom_slab (free с размером, до 4096). Первый агент (Sonnet, фон) делает kmem_cache + kmalloc/kfree/krealloc/kstrdup, /proc/slabinfo, переводит пользователей oom_slab и удаляет его.
Дальше, по просьбе пользователя, аккуратно и НЕСКОЛЬКИМИ агентами: ФС по экземплярам для mount ns (шаг 2 [[Namespaces]]). Где один экземпляр: ext2 (g_vol в block.c, bcache, g_handles), fat32 (volume, handles[8]), лимиты открытых файлов в devfs/procfs/sysfs/tmpfs. make_super в src/fs/vfs.c пускает ext2 только на устройство корня.

2026-12-03: kmalloc закоммичен, в QEMU утечек нет (tmpfs mount/umount, unshare -m); на железе и под давлением памяти не проверен.

**How to apply:** ФС переводить на kmalloc, состояние держать в context у vfs_super; один super на устройство (как sget).

**2026-12-07 ГОТОВО и ПРОВЕРЕНО в ВМ:** ФС по экземплярам. fs_registry: struct fs_source/fs_instance, fs_instance_get (sget, refcount)/put, probe_root через block_partition_scan (GPT/MBR 0x83/0x0B/0x0C/целый диск), fs_instance_get_esp + vfs_mount_boot. ext2 и fat32 без глобального состояния (struct ext2_volume/fat_volume на kmalloc), tmpfs/devfs/procfs/sysfs без статических лимитов. В ВМ: второй ext2 /dev/sdb на /mnt вместе с корнем, запись переживает umount/mount, EBUSY при открытом файле, unshare -m изолирует, umount внутри ns не освобождает экземпляр. block_device_raw_run: блокировка на кусок + io_throttle (поправил сам). Хвосты: vfs selftest шумит на крошечном initramfs; ls /dev показывает "/dev/sda" с полным путём; fallback-ядро делит /lib/modules/2.2.0 с новым (нужен каталог по полной версии с release).

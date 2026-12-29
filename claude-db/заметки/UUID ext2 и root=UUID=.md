---
тип: заметка
тема: файловые системы
статус: готово
обновлено: 2026-11-15
суть: 'mkfs пишет UUID, blkid, mkinitcpio, корень по cmdline; починены ksyms-cap и монтирование /boot; осталось встроить в установщик'
раньше: project_root_uuid
---
# UUID ext2 и root=UUID=

Сделано 2026-11-15, проверено в тестовой ВМ «ggghghg» (не «PureC OS-64»; главная ВМ с установленной системой не тронута):
- mkfs пишет ext2 ревизии 1 (rev_level=1, first_ino=11) и случайный UUID v4 в s_uuid (src/fs/ext2/format.c, krandom_fill). Ревизия 0 поля UUID не имеет.
- blkid (src/programs/utils/blkid, /sbin/blkid, man blkid.8): UUID/TYPE/LABEL/PARTUUID для ext2 и FAT32 через pc_disk_io; `blkid -U UUID` печатает имя раздела.
- ext2_init_root() в src/fs/ext2/ext2.c: корень монтируется ТОЛЬКО по `root=UUID=` из boot_cmdline(); без параметра ядро остаётся на initramfs (раньше ext2_init брал первый ext2 и перехватывал корень даже на live-ISO). vfs_mount_root_with_fs и обёртки после mkfs используют её. Установщик монтирует напрямую через ext2_super_mount_at, его это не трогает.
- Исправлены баги префикса /dev/ в fdisk и mkfs (ядро называет диски «/dev/sda»).

**Why:** имена sda/sdb нестабильны, пользователь захотел UUID как в Linux; без параметра live-ISO не должен подхватывать чужой ext2.

- mkinitcpio (src/programs/utils/mkinitcpio, /sbin, man mkinitcpio.8): `-r ROOT` (по умолчанию работающий корень через pc_ext2_super.partition_lba), `-b BOOTDIR` (/boot), `-u` назначить UUID, если нет (апгрейд ревизии 0→1), `-n` сухой прогон. Вписывает/заменяет `cmdline: root=UUID=` в каждой записи всех трёх limine.conf на /boot. Проверено на копии диска главной ВМ: fsck.vfat чисто.
- Найдены и исправлены два давних бага ядра: (1) kmod_so.c KSYM_CAP был 4096 при 8192 в ksyms.py (коммит 7f6a764) -> ВСЕ .so-модули молча не грузились («ksyms not ready»), random шёл на fallback; теперь грузятся (fat32.so, random hash-drbg); сетевые драйверы теперь тоже могут грузиться как .so, не проверено; (2) vfs_fat32_mount_boot() вызывался до block_device_init -> /boot (ESP) никогда не монтировался; вызов перенесён в syscall.c сразу после block_device_init.
- /boot монтирует ПЕРВУЮ найденную ESP по порядку дисков, не привязанную к корневому диску: при установке на второй диск mkinitcpio правит /boot ВРЕМЕННО чужой ESP, если у загруженного диска тоже есть ESP. Надёжнее привязать /boot к диску корня.
- sync (src/programs/utils/sync, /bin/sync, man sync.1, libc pc_sync): SYS_SYNC 410 -> vfs_sync -> ext2_bcache_checkpoint. Проверено: без sync файл после жёсткого poweroff НЕ доходит до диска, с sync доходит (проверка с хоста: `debugfs -R "ls -l /" "raw?offset=537919488"`, raw из VBoxManage clonemedium --format RAW). FAT32 /boot пишется сквозным образом.
- Тестовая ВМ «ggghghg»: SATA0 тестовый диск, SATA1 maincopy.vdi (клон диска главной ВМ, можно портить). Утилит sync/mount/dmesg в госте нет; журнал ядра: `grep ... /dev/kmsg`.

**How to apply / осталось:**
- Установленные системы без `cmdline: root=UUID=` с новым ядром грузятся в initramfs: лечится `mkinitcpio -u` (с live-ISO: `-r sdb2`, /boot = ESP целевого диска).
- Установщик (консольный, как archinstall) после mkfs и записи esp.img вызывает mkinitcpio -r <root> -u. Проверить, что ESP целевого диска смонтируется на /boot (см. выше) или дать syscall монтирования ESP по диску.
- Тест UUID-загрузки в ВМ: в меню Limine стрелка вверх остановить таймер, вниз к первой записи, `e`, вписать `cmdline: root=UUID=...` перед protocol, F10.
- Мелочи: fdisk показывает 19,5 GiB как «20G» (округление вверх); у System-раздела установки тип basic data, fdisk ставит Linux filesystem.
Связано: [[iwxctl, fdisk, mkfs-разделы]], [[ВМ]].

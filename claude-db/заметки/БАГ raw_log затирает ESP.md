---
тип: заметка
тема: файловые системы
статус: готово
обновлено: 2026-12-09
суть: '2026-12-09: vfs.c пишет klog на LBA 1024..3071, ESP с LBA 2048 → диск не грузится; ИСПРАВЛЕНО + ESP восстановлен, fallback-пункт тоже чинён'
раньше: project_raw_log_esp_bug
---
# БАГ raw_log затирает ESP

2026-12-09 после самосборки ядра в ВМ PureC-OS-Dev UEFI не видел FS на диске (BLK5 без FS1:). `dblk BLK5 0 1` в UEFI Shell: загрузочный сектор ESP забит текстом klog (fork/exec make ~3524 с аптайма). `dblk BLK4 2`: раздел 1 «PureC ESP» начинается с LBA 0x800 = 2048, System с 0x45000, Swap дальше.

Причина: `raw_log_init()` / `raw_log_write()` в src/fs/vfs.c (код с августа 2026, времена без GPT) пишут заголовок KLOG и лог по АБСОЛЮТНЫМ секторам выбранного диска: base 1024, до 2048 секторов. Как только лог > 1024 секторов (~512 КБ), запись заходит на LBA 2048+ и рушит FAT32 ESP (Limine пропадает). Вызывается из vfs_write_file/vfs_append_file для пути klog (is_klog_path), даже когда запись в файл на ext2 удалась. ext2-корень не задет.

**ИСПРАВЛЕНО 2026-12-09 (не закоммичено на момент записи):** сырой лог удалён из vfs.c целиком; ESP в ВМ восстановлен на хосте прямо в VDI (загрузочный сектор из esp.img того же ISO + FAT1 из FAT2, fsck.fat чистый), бэкап PureC-OS-Dev.vdi.bak-before-esp-fix. Заодно: запасной пункт Limine паниковал «cannot mount /boot/initramfs.cpio», т.к. mkinitcpio кладёт старый initramfs как /boot/initfb.cpi, а ядро искало только по имени — теперь initramfs_boot_image() берёт любой модуль с CPIO-магией 070701/070702; проверено: previous kernel грузится до стола. Ротацию mkinitcpio не делает для побайтово того же kernel.elf («already installed»).

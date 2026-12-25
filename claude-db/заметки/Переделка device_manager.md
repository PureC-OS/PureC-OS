---
тип: заметка
тема: ядро
статус: готово
обновлено: 2026-12-07
суть: '2026-12-07: этапы 1-2 ПРОВЕРЕНЫ в ВМ (switch_root, ФС и диски модулями, initramfs 644 КиБ); установка с нуля с ISO Test-DIST тоже ПРОВЕРЕНА (initramfs 644 КиБ от mkinitcpio -g); полная переделка драйверов позже'
раньше: project_devman_refactor
---
# Переделка device_manager

Пользователь хочет: все драйверы подключать через device_manager одним интерфейсом, а не по всему ядру. Карта (2026-11-21): devman_claim_probe — пустышка (флаг driver_bound без реальной привязки), devman_register_builtin_drivers зовётся дважды (kernel.c и devman_autoload), ~12 драйверов сами обходят PCI, init размазан по kernel.c / init.c / syscall.c:2942-2954 / net_service.c / boot.c+grub_main.c. block_device.c — switch по транспортам и арифметика индексов (отсюда баг: raw_run без USB), /dev/sdX строят 4 драйвера. Образец ops-слоя: wifi_ops, net_device_ops. USB-шины в devman нет.
План: 1) настоящий probe/remove + приоритеты + убрать двойную регистрацию; 2) block_ops + реестр имён; 3) перевести ahci/nvme/xhci/ehci/ata, сеть, hda, svga на probe; 4) USB-шина + hotplug; 5) ps2/i2c-hid/battery/serial.
**2026-12-07:** пользователь расширил задачу: device manager (PCI/PCIe + ACPI → глобальный реестр) + driver manager (подбор драйвера под устройство) + переделка kmod + крошечный initramfs (только драйверы для корня), ядро само выкидывает initramfs из RAM и меняет корень, драйверы/модули грузятся с диска из /lib/modules. CPython отложен. Сейчас: initramfs ~25 МБ и висит «подложкой» под корнем диска (vfs.c overlay), не освобождается; kmod_so.c грузит .so-модули, devman ищет в /lib/modules и /bin/modules; g_devices — статический массив.
**2026-12-07 ЭТАП 1 ПРОВЕРЕН в ВМ PureC-DIST:** ядро само делает switch_root (syscall.c root_switch_from_initramfs, проверка /sbin/init через vfs_ext2_stat), initramfs_release + pmm_release_range вернули 24284 KiB, fat32.so с диска после корня, модули /lib/modules/<kernel_version>/ затем плоско, firmware_load() (src/kernel/module/firmware.c), iwx переведён. Этап 2 (не начат): mkinitcpio собирает крошечный cpio по /etc/mkinitcpio.conf, пакет ядра кладёт модули в /lib/modules/<ver>/, установщик/ESP. Найдено: mkinitcpio -P ставит не все модули (нет acpi/crypt/fat32.so/random.so/wolf.so — похоже лимит ENTRY_MAX) и пишет «kernel-fallback.ver: Bad file descriptor» на FAT32.
**2026-12-07 ЭТАП 2 ПРОВЕРЕН в ВМ:** ext2/fat32/ahci/ata/xhci/ehci — модули (.so, module_init), fs_registry (register_filesystem), block_driver_register; ядро грузит /etc/initramfs.modules из cpio сразу после монтирования initramfs; initramfs 644 КиБ (было 24.8 МиБ), mkinitcpio -P/-g собирает его по /etc/kernel/manifest.conf (шаблон в пакете ядра usr/lib/kernel/<ver>/manifest.conf, копируется если нет), fallback initfb.cpi/kernelfb.ver (FAT32 создаёт только 8.3). Риски: ehci DMA выше 4 ГиБ, xhci.so ~5 МБ .bss. «irq: storm? vector=0x02 (irq-1)» 3-12 тыс/с — СТАРОЕ (детектор с V2.0.0, idt.c:163), не от модулей; отдельная задача на потом (PS/2 irq не снимается?).
**How to apply:** не начинать без явного «да»; спросить, сам или агентом в фоне. Связано: [[Все syscalls на CPU0 (BKL)]].

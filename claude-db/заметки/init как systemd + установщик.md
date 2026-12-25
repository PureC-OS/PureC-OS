---
тип: заметка
тема: система
статус: готово
обновлено: 2026-11-16
суть: 'юниты, initctl/systemctl, /sbin/installer; проверено на хосте, не в ВМ'
раньше: project_init_units
---
# init как systemd + установщик

2026-11-16 по просьбе пользователя («init как systemd, будет поднимать всё»; масштаб «юниты + зависимости», без сокет-активации/cgroups):
- src/programs/init/main.c: юниты из /etc/init/system, /run/init/system, /usr/lib/init/system; .wants/.requires метки; шаблоны @; цели sysinit/multi-user/graphical/rescue; default из init.unit=/text/single/ /etc/init/default.target; рестарт с троттлингом 5/10 с; логи /var/log/init/ЮНИТ.log; IPC файлами /run/init/req/<pid>.req → .ans (unix-сокеты не использованы — в госте не проверены), состояние /run/init/units. inittab удалён.
- initctl (+ /bin/systemctl), reboot сначала просит init. Ядро больше не запускает /bin/netd (src/kernel/core/init.c) — netd.service.
- Хост-тест: unshare -Urpfm --mount-proc, init через exec как PID 1, tmpfs на /etc /run /var/log; скрипт в scratchpad сессии (inittest.sh) — 18/18.
- /sbin/installer (src/programs/installer): ПЕРЕПИСАН в TUI-меню как archinstall (первая версия-анкета вызвала гнев: «это не тот установщик»): главное меню со значениями, подменю, поиск /, --config; хост-тест drive.py через pty со stub_installer.h (scratchpad сессии) 20/20. Работает над ядерным pc_install_start_accounts; после установки «/» = новый раздел, зовёт mkinitcpio -u и pkg; графика = пакет «userspace» из [trusted] (спрашивает URL, если нет). Риск: mkinitcpio может не найти ESP целевого диска на /boot (см. [[UUID ext2 и root=UUID=]]).

**How to apply:** всё собрано (make iso OK), в ВМ не проверено — первым делом проверять загрузку (getty поднимаются init'ом, netd стартует), потом installer. Связано: [[Пакетный менеджер pkg]], [[Ядерные консоли tty1-6, стол удалён из ядра]].

2026-11-16 первая установка в ВМ «hgh» (ВМ пользователя для тестов установщика; «ggghghg» — другая, не путать; смотреть `VBoxManage list runningvms`): ядро прошло, но (1) install_header_module пропускает файлы size 0 → пустые .wants-метки не копировались (сделал непустыми); (2) mkinitcpio: нет limine.conf под /boot — добавлен vfs_fat32_mount_boot_device, вызывается в install_worker (syscall.c) после успеха; (3) pkg: релизы пустые. Исправлено, ISO пересобран, повторная установка не проверена.
2026-11-16 вторая установка в «hgh» ПРОШЛА: limine.conf на ESP диска получил root=UUID=<sda2>, метки getty/netd скопированы; init на live поднял getty tty1-6 и netd. ВМ «hgh» грузится с dvd раньше диска (boot2=dvd) — для проверки загрузки с диска нужно вынуть ISO/поменять порядок (это решает пользователь). Добавлены Type=idle (getty), df с именем раздела, statvfs для ramfs-корня.

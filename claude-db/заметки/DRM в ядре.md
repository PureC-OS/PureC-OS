---
тип: заметка
тема: графика
статус: в работе
обновлено: 2026-12-29
суть: '/dev/dri/card0 собран: буферы, режимы, page flip, PRIME, ABI как в Linux. В ВМ не запускалось. Дальше свойства, atomic, курсор, libdrm, Mesa'
---
# DRM в ядре

Решение пользователя 2026-12-29: делать DRM под систему. Дальняя цель: Mesa, потом Hyprland. Стоит рядом со старым выводом, `videod` его не использует.

## Устройство
- `include/drivers/chardev.h`, `src/kernel/devices/chardev.c`: общий слой для `/dev/...` с `ioctl`, `mmap`, `poll`. Новый вызов `ioctl` (243), вид дескриптора `FD_KIND_DEVICE`.
- `src/drivers/drm/`: `drm_device.c` (открытие, права, раздача команд), `drm_buffer.c` (буферы, PRIME), `drm_framebuffer.c` (показ), `drm_mode.c` (режимы), `drm_vblank.c` (перелистывание и события), `screen.c` (драйвер поверх `video.c` и `gop`).
- `include/drivers/drm.h`: что нужно от драйвера экрана. `include/uapi/drivers/drm.h`: ABI, сверен с `/usr/include/drm` (141 проверка).
- Буфер это shm-объект, PRIME отдаёт его fd.
- Vblank программный, 60 Гц. Показ это копия в экран.
- Экран берётся через `display_owner_claim`: пока работает `videod`, `SETCRTC` отвечает `EBUSY`. Чтобы проверить показ, стол остановить: `sudo initctl stop videod`.

## Правило замков
Под `device->lock` нельзя трогать память программы и таблицу дескрипторов: умирающий процесс закрывает DRM, держа замок процессов. Такие команды помечены `COMMAND_UNLOCKED`. Очередь ожидания лежит в устройстве, а не в файле.

## Чего нет
- Свойства, плоскости, atomic, курсор, гамма, второй монитор, render node.
- `ioctl` терминала по-прежнему отдельно (`tty_ioctl`).

## Дальше
1. Проверка в ВМ: программа `drmtest` в scratchpad.
2. Свойства и плоскости, потом atomic: без них не живут wlroots и aquamarine.
3. libdrm, затем Mesa с llvmpipe в Test-DIST.

Связано: [[Переделка ядра, слои и Kconfig]], [[3D на VMSVGA]], [[Драйвер Intel Iris Xe]], [[Порт Wayland]].

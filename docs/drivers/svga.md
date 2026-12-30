# Драйвер VMware SVGA II

Драйвер виртуального видеоадаптера VMware SVGA II (PCI `15AD:0405`). Его отдают QEMU с `-vga vmware`, VirtualBox в режиме VMSVGA и VMware. Адаптер работает через регистры ввода-вывода и FIFO команд в памяти. Драйвер нужен, чтобы ускорить вывод: вместо записи в framebuffer можно послать команду `UPDATE` с прямоугольником, а хост перерисует окно сам. Если адаптер недоступен, всё работает через GOP без ускорения.

## Расположение

Всё лежит в `src/drivers/gpu/virtual/`, там же `Kconfig` и `Makefile`.

| Файл | Назначение |
|------|------------|
| `svga.h`, `svga3d.h` | Публичный API 2D- и 3D-части |
| `svga_reg.h` | Номера регистров, FIFO и возможностей |
| `svga_internal.h` | Состояние карты и внутренние функции |
| `svga_drv.c` | Запуск, связь с `video.c` |
| `svga_pci.c` | Поиск карты, порты, подбор версии, перенос портов |
| `svga_fifo.c` | Кольцо команд FIFO |
| `svga_mode.c` | Смена разрешения |
| `svga_2d.c` | Команды `UPDATE`, `RECT_FILL`, `RECT_COPY` |
| `svga3d_cmd.h` | Команды и структуры VGPU10 |
| `svga3d_internal.h` | Состояние 3D-части и внутренние функции |
| `svga3d_drv.c` | Запуск 3D, проверка возможностей хоста |
| `svga3d_cmdbuf.c` | Командные буферы |
| `svga3d_object.c` | MOB, surface и таблицы объектов |
| `svga3d_context.c` | DX-контекст и неизменное состояние |
| `svga3d_shader.c` | Шейдеры (токены SM4) |
| `svga3d_float.c` | Сборка float из целых чисел |
| `svga3d_texture.c` | Текстуры |
| `svga3d_draw.c` | Пачки вершин и отправка кадра |
| `svga3d_damage.c` | Изменившаяся область экрана |
| `svga3d_screen.c` | Screen target и откат на framebuffer |

Память для карты берётся через `dma_alloc` и `dma_free` из `include/drivers/device.h`, порты через `struct io_region`, лог через `<kernel/klog.h>`.

## Публичный API

| Функция | Что делает |
|---------|------------|
| `bool svga_is_available(void)` | Карта запущена и готова |
| `void *svga_fb_virt(void)` | Виртуальный адрес framebuffer (с учётом смещения `FB_OFFSET`) |
| `uint32_t svga_pitch_pixels(void)` | Шаг строки в пикселях |
| `bool svga_mode_fits(w, h)` | Влезет ли режим в карту |
| `bool svga_set_mode(w, h, &aw, &ah)` | Сменить разрешение, вернуть фактическое |
| `bool svga_fill(color, x, y, w, h)` | Команда `RECT_FILL`, если поддерживается |
| `bool svga_copy(sx, sy, dx, dy, w, h)` | Команда `RECT_COPY`, если поддерживается |
| `void svga_sync(void)` | Ждёт, пока хост закончит обработку FIFO (`SYNC` + `BUSY`) |

## Инициализация (`svga_init` в `svga_drv.c`)

1. `svga_pci_find` ищет `15AD:0405` в списке устройств PCI.
2. `svga_pci_attach` включает порты, память и bus master, забирает BAR0.
3. Подбор версии: пишется `0x90000002` и читается обратно, затем `0x90000001` и `0x90000000`. Если ничего не подошло, порты переносятся на свободный адрес (поиск с `0x5000`) и подбор повторяется. Не помогло, BAR0 возвращается на место.
4. Установка режима 1920x1080: `ENABLE=0`, `WIDTH`, `HEIGHT`, `BPP`, `ENABLE=1`. Результат читается обратно. Требуется 32 бита на пиксель и `bytes_per_line == width * 4`.
5. Чтение `FB_SIZE`, `MEM_SIZE` (объём FIFO), отображение BAR1 (framebuffer) и BAR2 (FIFO).
6. Инициализация FIFO: `MIN` = число регистров × 4, `MAX` = размер FIFO, `NEXT_CMD` и `STOP` = `MIN`. Затем `CONFIG_DONE = 1`.

При ошибке причина пишется в лог и строку состояния, ядро остаётся на GOP.

## Записи в FIFO

- `svga_fifo_submit` ждёт места под команду целиком, пишет слова и только потом двигает `NEXT_CMD`. Карта не видит команду наполовину.
- Если карта не освободила место, команда отбрасывается, ядро не висит.
- Команды: `UPDATE` (1, 4 аргумента), `RECT_FILL` (2, 5 аргументов), `RECT_COPY` (3, 6 аргументов).

Координаты обрезаются по размеру экрана, пустые прямоугольники отбрасываются.

## Где используется

- `src/drivers/display/video.c`: выбирает драйвер через `svga_video_driver` и меняет режим.
- `src/drivers/drm/screen.c`: список режимов для DRM.
- `src/arch/x86_64/boot/boot.c`: `video=gop`, `nogpu`, `video=safe` запрещают SVGA, `video=svga` и `video=gpu` требуют его, `video=2d` и `no3d` выключают 3D.

## Ограничения

- Работает только с 32-битным режимом.
- `svga_fill`, `svga_copy` и `svga_sync` пока никто не вызывает. Рисование идёт через backbuffer GOP и `UPDATE`.
- Ожидание карты ограничено числом попыток, а не временем.

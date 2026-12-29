---
тип: заметка
тема: графика
статус: устарело
обновлено: 2026-12-09
суть: 'УСТАРЕЛО: код ЕСТЬ (src/drivers/display/svga3d.c, DX-контекст, screen target, quad/triangle); включается 3D в VBox, no3d/video=2d в cmdline'
раньше: project_svga3d_gpu
---
# 3D на VMSVGA

Цель пользователя (2026-11-11): 3D-ускорение на виртуальной видеокарте, GPU-композитор (окна как текстуры, без программной перерисовки), потом переделать C-экран логина `src/programs/login/main.c`. Кода 3D пока НЕТ — потрачена сессия на разведку, пользователь зол на расход лимита: дальше сразу писать код, не читать исходники заново.

Факты (проверено загрузкой в VBox 7.2.22, Linux-хост, DXVK):
- QEMU `-vga vmware`: caps=0xe3, FIFO 64K — 3D нет вообще.
- VBox VMSVGA + 3D: caps=0x9df6c2e2 (DX, GBOBJECTS, COMMAND_BUFFERS, CMD_BUFFERS_2, CAP2). Бэкенд DX11 через DXVK, значит только VGPU10 (DX-команды); старый VGPU9 (context define/draw primitives) там не реализован.
- ВМ «PureC OS-64» уже на vmsvga + accelerate3d on; UART выключен (serial-лога нет). Пользователь разрешил тестировать в ней и пересобирать bin/purec_limine.iso. Отдельную тестовую ВМ не создавать — он её удалил.

Что нужно устройству (по исходникам VBox DevVGA-SVGA*.cpp):
- Командные буферы: SVGACBHeader 64 байта (выравнивание 64), данные по физ. адресу ptr.pa подряд, запись в REG_COMMAND_HIGH(49)/LOW(48)|ctx; сначала DC-буфер (ctx 0x3f) с SVGA_DC_CMD_START_STOP_CONTEXT{1,0}. Флаги NO_IRQ|DX_CONTEXT, статус и errorOffset пишутся в заголовок — по ним отлаживать.
- SET_OTABLE_BASE64 для MOB/SURFACE/CONTEXT/SHADER/SCREENTARGET/DXCONTEXT (записи 16/64/8/16/64/8 байт), validSizeInBytes=0. Формат SVGA3D_MOBFMT_RANGE(3) работает: непрерывная физпамять без таблиц страниц.
- DX_DEFINE_CONTEXT, DX_SET_COTABLE для всех типов (MOB только задаёт размер), шейдеры — сырой поток токенов SM4 в MOB (сигнатуры устройство строит само из dcl).
- Вывод: поверхность SCREENTARGET|BIND_RENDER_TARGET с привязанным MOB, DEFINE/BIND/UPDATE_GB_SCREENTARGET. После этого обычный кадровый буфер не показывается; возврат — запись REG_WIDTH/HEIGHT + ENABLE.
- Текстуры: DEFINE_GB_SURFACE_V3 + BIND_GB_SURFACE + UPDATE_GB_IMAGE(box).

Выбранная архитектура:
- `svga3d.c`: устройство; всё вызывается под comp_lock композитора.
- В 3D-режиме gop рисует в буфер F в обычной памяти (текстура-подложка); `svga_update` помечает грязную область F вместо FIFO.
- В `src/gfx/compositor.c` все выводы идут через `present_locked` — в GPU-режиме он только просит кадр; пиксели окон (уже непрерывная физпамять) становятся текстурами через MOB RANGE, грязные области — из `mark_dirty`.
- Ядро собрано с -mgeneral-regs-only: float-биты для вершин собирать целочисленно.
- При ошибке буфера или панике — откат на обычный режим.

**Why:** чтобы следующая сессия начинала с кода, а не с повторного чтения VBox.
**How to apply:** начинать с минимального шага (буферы + OTable + screen target поверх F, без шейдеров), проверять в «PureC OS-64». См. [[PureC OS project overview]], [[ВМ]].

**Обновление 2026-11-11 (вечер), код написан, не закоммичен:**
- `src/drivers/display/svga3d.c/.h` — шаг 1 ПРОВЕРЕН в «PureC OS-64»: командные буферы, OTable, screen target, рабочий стол 1920x1080 шёл через 3D-путь, смена режима работала (лог `video: VMware SVGA 3D active (screen target)`).
- Шаг 2 (DX-контекст, COTable, шейдеры VS/PS токенами SM4, состояния, вершинный буфер, текстуры, `svga3d_quad`/`svga3d_triangle`/`svga3d_frame_begin/end`, отдельный render target) написан и собирается, но в ВМ НЕ ЗАПУСКАЛСЯ — первый же запуск покажет в логе `svga3d: DX setup failed at <этап>` или `buffer status=.. offset=.. cmd=..`.
- Обвязка: `svga_update` в 3D-режиме зовёт `svga3d_front_dirty`; `svga_reg_get/set`, `svga_legacy_restore` в svga.c; `gop_retarget_front`; kernel.c включает 3D после `svga_init`; `video=2d`/`no3d` в cmdline отключает; display_mode.c пересоздаёт экран при смене режима; паника → `svga3d_panic()`.
- Известный баг: в `svga3d_flush` гонка — если `dirty_take` ничего не взял, выходим без повторной проверки `dirty_valid` после снятия `render_busy`; обновление теряется (видно как следы при перетаскивании окна). Чинить: после снятия флага всегда `if (!dirty_valid) return;` и крутить цикл. То же в ветке `d.dx` без колбэка.
- Не сделано: интеграция в `src/gfx/compositor.c` (окна как текстуры через `svga3d_texture_create(w->phys, aw, ah)`, `present_locked` → запрос кадра, курсор квадом, `svga3d_set_frame_request` с trylock на comp_lock), экран логина.
- UART в ВМ я включал (`serial.log` в папке ВМ), к концу сессии он снова off — пользователь параллельно сам перезапускал ВМ и пересобирал ISO; не трогать ВМ, пока он за ней.

2026-12-09: запись устарела. В ядре есть src/drivers/display/svga3d.c (~1200 строк): command buffers, MOB, DX-контекст, screen target, svga3d_quad/triangle для композитинга. kernel.c: svga_init → svga3d_start → svga3d_screen_setup, иначе 2D FIFO. Отключение: no3d / video=2d в cmdline. В CHANGELOG V2.1/V2.2 не упомянуто.
